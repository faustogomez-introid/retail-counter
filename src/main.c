
#include "gst-nvdssr.h"
#include "gst/gstbin.h"
#include "gst/gstbuffer.h"
#include "gst/gstbus.h"
#include "gst/gstcaps.h"
#include "gst/gstclock.h"
#include "gst/gstdebugutils.h"
#include "gst/gstelement.h"
#include "gst/gstelementfactory.h"
#include "gst/gstevent.h"
#include "gst/gstmemory.h"
#include "gst/gstmessage.h"
#include "gst/gstobject.h"
#include "gst/gstpad.h"
#include "gst/gstpipeline.h"
#include "gst/gststructure.h"
#include "gst/gstutils.h"
#include "gstnvdsmeta.h"
#include "nvds_roi_meta.h"
#include "nvdsmeta.h"
#include "nvll_osd_struct.h"
#include <cuda_runtime_api.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <gst/gst.h>
#include <gst/rtsp-server/rtsp-server.h>
#include <gstnvdsinfer.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#define MAX_SOURCES 4
#define CLIP_BEFORE_S 5
#define CLIP_AFTER_S 10

/* which face landmarks run (only one at a time): FPENet (80 points, nvinfer
 * on the GPU, drawn by the probe) or ONet (5 points, OpenCV on the CPU,
 * drawn by the retailcv plugin). Chosen with LANDMARKS=fpenet|onet. */
typedef enum { LANDMARKS_FPENET, LANDMARKS_ONET } LandmarkModel;
static LandmarkModel landmark_model = LANDMARKS_FPENET;

typedef struct {
  guint id;
  guint source_id;
  const char *name;
  guint num_points;
  gint pts[8][2];
} Zone;

static Zone zones[] = {
    {.id = 1,
     .source_id = 0,
     .name = "left door",
     .num_points = 4,
     .pts = {{130, 340}, {100, 500}, {180, 510}, {180, 330}}},
    {.id = 2,
     .source_id = 0,
     .name = "right door",
     .num_points = 4,
     .pts = {{1100, 340}, {1100, 500}, {1200, 510}, {1200, 330}}},
    {.id = 3,
     .source_id = 1,
     .name = "left aisle",
     .num_points = 5,
     .pts = {{530, 100}, {360, 719}, {0, 719}, {0, 623}, {380, 100}}},
    {.id = 4,
     .source_id = 1,
     .name = "right aisle",
     .num_points = 4,
     .pts = {{600, 100}, {670, 719}, {1100, 719}, {750, 100}}},
    /* cam4: the classifier ROI. nvdspreprocess only takes rectangles, so
     * roi-params-src-3 in the preprocess config is this zone's bounding box:
     * left;top;width;height = 480;586;800;134 */
    {.id = 5,
     .source_id = 3,
     .name = "drive-thru lane",
     .num_points = 4,
     .pts = {{480, 586}, {1279, 586}, {1279, 719}, {540, 719}}}};

static const guint num_zones = G_N_ELEMENTS(zones);

static GHashTable *seen_people[MAX_SOURCES];
static GstElement *sources[MAX_SOURCES];
static GHashTable *entry_times[G_N_ELEMENTS(zones)];

static const Zone *zone_by_id(guint zone_id) {
  for (guint z = 0; z < num_zones; z++)
    if (zones[z].id == zone_id)
      return &zones[z];
  return NULL;
}

static gboolean is_inside_polygon(const Zone *zone, gfloat px, gfloat py) {
  gboolean inside = FALSE;
  for (int i = 0, j = zone->num_points - 1; i < zone->num_points; j = i++) {
    gfloat xi = (gfloat)zone->pts[i][0], yi = (gfloat)zone->pts[i][1];
    gfloat xj = (gfloat)zone->pts[j][0], yj = (gfloat)zone->pts[j][1];

    if (((yi > py) != (yj > py)) &&
        (px < (xj - xi) * (py - yi) / (yj - yi) + xi)) {
      inside = !inside;
    }
  }
  return inside;
}

#define NVDS_USER_POLYGON_DWELL_META                                           \
  (nvds_get_user_meta_type((gchar *)"NVIDIA.USER.POLYGON_DWELL"))

typedef enum { NONE, ENTER, LEAVE } Event;

typedef struct PolygonDwellMeta {
  gboolean is_inside;
  gdouble dwell_time_sec;
  guint zone_id;
  Event event;
} PolygonDwellMeta;

static gpointer copy_dwell_meta(gpointer data, gpointer user_data) {
  NvDsUserMeta *user_meta = (NvDsUserMeta *)data;
  PolygonDwellMeta *src_meta = (PolygonDwellMeta *)user_meta->user_meta_data;
  if (!src_meta)
    return NULL;

  PolygonDwellMeta *dst_meta =
      (PolygonDwellMeta *)g_malloc(sizeof(struct PolygonDwellMeta));
  dst_meta->is_inside = src_meta->is_inside;
  dst_meta->dwell_time_sec = src_meta->dwell_time_sec;
  dst_meta->zone_id = src_meta->zone_id;
  dst_meta->event = src_meta->event;
  return (gpointer)dst_meta;
}

static void release_dwell_meta(gpointer data, gpointer user_data) {
  NvDsUserMeta *user_meta = (NvDsUserMeta *)data;
  if (user_meta->user_meta_data) {
    g_free(user_meta->user_meta_data);
    user_meta->user_meta_data = NULL;
  }
}

static void cb_sr_done(GstElement *bin, gpointer info_ptr, gpointer user_data,
                       gpointer data) {
  NvDsSRRecordingInfo *info = (NvDsSRRecordingInfo *)info_ptr;
  guint src =
      GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(bin), "source-index"));
  guint64 id = GPOINTER_TO_SIZE(user_data);

  gchar *from = g_build_filename(info->dirpath, info->filename, NULL);
  gchar *to =
      g_strdup_printf("clips/src%u_id%" G_GUINT64_FORMAT ".mp4", src, id);
  if (g_rename(from, to) == 0)
    g_print("[CLIP] saved %s (%.1f s)\n", to, info->duration / 1000.0);
  else
    g_printerr("[CLIP] saved as %s (rename failed)\n", from);
  g_free(from);
  g_free(to);
}

static void cb_newpad(GstElement *decodebin, GstPad *decoder_src_pad,
                      gpointer data) {
  GstCaps *caps = gst_pad_query_caps(decoder_src_pad, NULL);
  const GstStructure *str = gst_caps_get_structure(caps, 0);
  const gchar *struct_name = gst_structure_get_name(str);

  if (!strncmp(struct_name, "video", 5)) {
    GstElement *streammux = (GstElement *)data;
    guint idx = GPOINTER_TO_UINT(
        g_object_get_data(G_OBJECT(decodebin), "source-index"));
    gchar pad_name[32];
    g_snprintf(pad_name, sizeof(pad_name), "sink_%u", idx);
    GstPad *sinkpad = gst_element_get_request_pad(streammux, pad_name);
    if (!sinkpad || gst_pad_link(decoder_src_pad, sinkpad) != GST_PAD_LINK_OK) {
      g_printerr("Failed to link to stream muxer.\n");
    }
    if (sinkpad) {
      gst_object_unref(sinkpad);
    }
    gst_caps_unref(caps);
  }
}

static gboolean on_sigint(gpointer data) {
  g_print("\nCtrl+C: stopping\n");
  GST_DEBUG_BIN_TO_DOT_FILE(GST_BIN(data), GST_DEBUG_GRAPH_SHOW_MEDIA_TYPE,
                            "retail-counter");
  gst_element_send_event(GST_ELEMENT(data), gst_event_new_eos());
  return G_SOURCE_REMOVE;
}

static GstPadProbeReturn
osd_sink_pad_buffer_probe(GstPad *pad, GstPadProbeInfo *info, gpointer data) {
  GstBuffer *buf = (GstBuffer *)info->data;
  NvDsBatchMeta *batch_meta = gst_buffer_get_nvds_batch_meta(buf);

  for (NvDsMetaList *l_frame = batch_meta->frame_meta_list; l_frame != NULL;
       l_frame = l_frame->next) {
    NvDsFrameMeta *frame_meta = (NvDsFrameMeta *)(l_frame->data);

    for (NvDsMetaList *l_obj = frame_meta->obj_meta_list; l_obj != NULL;
         l_obj = l_obj->next) {
      NvDsObjectMeta *obj_meta = (NvDsObjectMeta *)(l_obj->data);

      /* Loop through the object's user metadata list */
      for (NvDsMetaList *l_user = obj_meta->obj_user_meta_list; l_user != NULL;
           l_user = l_user->next) {
        NvDsUserMeta *user_meta = (NvDsUserMeta *)(l_user->data);

        if (user_meta->base_meta.meta_type == NVDS_USER_POLYGON_DWELL_META) {
          PolygonDwellMeta *dwell_meta =
              (PolygonDwellMeta *)user_meta->user_meta_data;

          /* after the tiler every object sits in one frame meta, so
             frame_meta->source_id is 0 here: take the camera from the zone */
          const Zone *zone = zone_by_id(dwell_meta->zone_id);
          if (!zone)
            continue;

          if (dwell_meta->event == ENTER)
            g_print("[ZONE] cam %u: person %" G_GUINT64_FORMAT
                    " entered \"%s\"\n",
                    zone->source_id, obj_meta->object_id, zone->name);
          else if (dwell_meta->event == LEAVE)
            g_print("[ZONE] cam %u: person %" G_GUINT64_FORMAT
                    " left \"%s\" after %.1f s\n",
                    zone->source_id, obj_meta->object_id, zone->name,
                    dwell_meta->dwell_time_sec);
        }
      }
    }
  }
  return GST_PAD_PROBE_OK;
}

static NvOSD_LineParams *next_line(NvDsDisplayMeta **dm, NvDsFrameMeta *frame,
                                   NvDsBatchMeta *batch) {
  if ((*dm)->num_lines == MAX_ELEMENTS_IN_DISPLAY_META) {
    nvds_add_display_meta_to_frame(frame, *dm);
    *dm = nvds_acquire_display_meta_from_pool(batch);
  }
  return &(*dm)->line_params[(*dm)->num_lines++];
}

static NvOSD_CircleParams *
next_circle(NvDsDisplayMeta **dm, NvDsFrameMeta *frame, NvDsBatchMeta *batch) {
  if ((*dm)->num_circles == MAX_ELEMENTS_IN_DISPLAY_META) {
    nvds_add_display_meta_to_frame(frame, *dm);
    *dm = nvds_acquire_display_meta_from_pool(batch);
  }
  return &(*dm)->circle_params[(*dm)->num_circles++];
}

static NvOSD_TextParams *next_label(NvDsDisplayMeta **dm, NvDsFrameMeta *frame,
                                    NvDsBatchMeta *batch) {
  if ((*dm)->num_labels == MAX_ELEMENTS_IN_DISPLAY_META) {
    nvds_add_display_meta_to_frame(frame, *dm);
    *dm = nvds_acquire_display_meta_from_pool(batch);
  }
  return &(*dm)->text_params[(*dm)->num_labels++];
}

static void draw_zones(NvDsDisplayMeta **dm, NvDsFrameMeta *frame,
                       NvDsBatchMeta *batch) {
  for (guint z = 0; z < num_zones; z++) {
    const Zone *zone = &zones[z];
    if (zone->source_id != frame->source_id)
      continue;
    for (guint i = 0; i < zone->num_points; i++) {
      guint next = (i + 1) % zone->num_points;
      NvOSD_LineParams *line = next_line(dm, frame, batch);
      line->x1 = zone->pts[i][0];
      line->y1 = zone->pts[i][1];
      line->x2 = zone->pts[next][0];
      line->y2 = zone->pts[next][1];
      line->line_width = 3;
      line->line_color = (NvOSD_ColorParams){0.0, 1.0, 0.0, 1.0};
    }
    NvOSD_TextParams *label = next_label(dm, frame, batch);
    label->display_text = g_strdup(zone->name);
    label->x_offset = zone->pts[0][0];
    label->y_offset = zone->pts[0][1];
    label->font_params.font_color = (NvOSD_ColorParams){1.0, 1.0, 0.0, 1.0};
    label->font_params.font_name = g_strdup("Serif");
    label->font_params.font_size = 10;
  }
}

static gboolean is_tracked_person(const NvDsObjectMeta *obj) {
  return obj->class_id == 0 && obj->unique_component_id == 1 &&
         obj->object_id != UNTRACKED_OBJECT_ID;
}

static void on_new_person(guint src, NvDsObjectMeta *obj) {

  gpointer key = GSIZE_TO_POINTER(obj->object_id);
  g_hash_table_add(seen_people[src], key);
  g_print("[PERSON] cam %u: new person %" G_GUINT64_FORMAT " (total %u)\n", src,
          obj->object_id, g_hash_table_size(seen_people[src]));
  gboolean busy = FALSE;
  g_object_get(G_OBJECT(sources[src]), "smart-rec-status", &busy, NULL);
  if (busy) {
    g_print("[CLIP] cam %u: person %" G_GUINT64_FORMAT
            " is in the clip being recorded\n",
            src, obj->object_id);
  } else {
    NvDsSRSessionId session = 0;
    g_signal_emit_by_name(sources[src], "start-sr", &session, CLIP_BEFORE_S,
                          CLIP_AFTER_S, GSIZE_TO_POINTER(obj->object_id));
  }
}

static void draw_feet(NvDsDisplayMeta **dm, NvDsFrameMeta *frame,
                      NvDsBatchMeta *batch, gfloat foot_x, gfloat foot_y) {

  NvOSD_CircleParams *circle = next_circle(dm, frame, batch);
  circle->xc = foot_x;
  circle->yc = foot_y;
  circle->radius = 10;
  circle->circle_color = (NvOSD_ColorParams){0.0, 0.0, 1.0, 1.0};
}

static void update_dwell(const Zone *zone, const NvDsFrameMeta *frame,
                         const NvDsObjectMeta *obj, gfloat foot_x,
                         gfloat foot_y, PolygonDwellMeta *dwell) {

  gboolean inside = is_inside_polygon(zone, foot_x, foot_y);
  gdouble dwell_sec = 0.0;
  guint64 obj_id = obj->object_id;
  /* position of this zone in zones[] = index of its table */
  GHashTable *table = entry_times[zone - zones];

  if (inside) {
    GstClockTime *start_pts =
        (GstClockTime *)g_hash_table_lookup(table, &obj_id);

    if (!start_pts) {
      guint64 *key = g_new(guint64, 1);
      *key = obj_id;

      start_pts = g_new(GstClockTime, 1);
      *start_pts = frame->buf_pts;
      dwell->event = ENTER;
      g_hash_table_insert(table, key, start_pts);
    } else {
      dwell->event = NONE;
    }

    if (GST_CLOCK_TIME_IS_VALID(frame->buf_pts) &&
        frame->buf_pts >= *start_pts) {
      dwell_sec = (gdouble)(frame->buf_pts - *start_pts) / GST_SECOND;
    }
  } else {
    GstClockTime *start_pts =
        (GstClockTime *)g_hash_table_lookup(table, &obj_id);
    if (start_pts) {
      /* was inside until now: report the whole stay, then forget it */
      dwell->event = LEAVE;
      if (GST_CLOCK_TIME_IS_VALID(frame->buf_pts) &&
          frame->buf_pts >= *start_pts)
        dwell_sec = (gdouble)(frame->buf_pts - *start_pts) / GST_SECOND;
      g_hash_table_remove(table, &obj_id);
    } else {
      dwell->event = NONE;
    }
  }

  dwell->is_inside = inside;
  dwell->dwell_time_sec = dwell_sec;
  dwell->zone_id = zone->id;
}

/* everything done for one tracked person in one frame: first-seen
   handling, feet marker, and the dwell meta for each zone of its camera */
static void process_person(NvDsDisplayMeta **dm, NvDsFrameMeta *frame,
                           NvDsBatchMeta *batch, NvDsObjectMeta *obj) {
  guint src = frame->source_id;

  gpointer key = GSIZE_TO_POINTER(obj->object_id);
  if (!g_hash_table_contains(seen_people[src], key)) {
    on_new_person(src, obj);
  }

  gfloat foot_x = obj->rect_params.left + (obj->rect_params.width * 0.5f);
  gfloat foot_y = obj->rect_params.top + obj->rect_params.height;

  draw_feet(dm, frame, batch, foot_x, foot_y);

  for (guint z = 0; z < num_zones; z++) {
    const Zone *zone = &zones[z];
    if (zone->source_id != src)
      continue;

    PolygonDwellMeta dwell;
    update_dwell(zone, frame, obj, foot_x, foot_y, &dwell);

    /* attach while inside, and once more on the frame they leave */
    if (!dwell.is_inside && dwell.event != LEAVE)
      continue;

    if (dwell.is_inside) {
      g_free(obj->text_params.display_text);
      obj->text_params.display_text =
          g_strdup_printf("ID:%" G_GUINT64_FORMAT " | %.1fs", obj->object_id,
                          dwell.dwell_time_sec);
      obj->rect_params.border_color = (NvOSD_ColorParams){1.0, 0.0, 0.0, 1.0};
    }

    PolygonDwellMeta *dwell_copy = g_new(PolygonDwellMeta, 1);
    *dwell_copy = dwell;
    NvDsUserMeta *user_meta = nvds_acquire_user_meta_from_pool(batch);
    user_meta->user_meta_data = dwell_copy;
    user_meta->base_meta.meta_type = NVDS_USER_POLYGON_DWELL_META;
    user_meta->base_meta.copy_func = copy_dwell_meta;
    user_meta->base_meta.release_func = release_dwell_meta;

    nvds_add_user_meta_to_obj(obj, user_meta);
  }
}

/* FPENet output on one face: pointers to its 80 (x, y) keypoints, in the
   80x80 crop, and their 80 confidences. FALSE if the face has none (faces
   under input-object-min-* are skipped by nvinfer). The memory belongs to
   nvinfer: read it during the probe only, never free it. */
static gboolean find_landmarks(const NvDsObjectMeta *face, float **kp,
                               float **conf) {
  *kp = NULL;
  *conf = NULL;
  for (NvDsUserMetaList *l_user = face->obj_user_meta_list; l_user != NULL;
       l_user = l_user->next) {
    NvDsUserMeta *user_meta = (NvDsUserMeta *)(l_user->data);
    if (user_meta->base_meta.meta_type != NVDSINFER_TENSOR_OUTPUT_META)
      continue;
    NvDsInferTensorMeta *tensor_meta =
        (NvDsInferTensorMeta *)user_meta->user_meta_data;
    for (guint i = 0; i < tensor_meta->num_output_layers; i++) {
      const char *name = tensor_meta->output_layers_info[i].layerName;
      if (g_strcmp0(name, "softargmax") == 0)
        *kp = (float *)tensor_meta->out_buf_ptrs_host[i];
      else if (g_strcmp0(name, "softargmax:1") == 0)
        *conf = (float *)tensor_meta->out_buf_ptrs_host[i];
    }
    /* one tensor meta per face from this model: stop looking */
    break;
  }
  return *kp != NULL && *conf != NULL;
}

/* draw the 80 facial landmarks of one face, scaled from the 80x80 crop
   to the face box */
static void process_face(NvDsDisplayMeta **dm, NvDsFrameMeta *frame,
                         NvDsBatchMeta *batch, NvDsObjectMeta *face) {
  float *kp, *conf;
  if (!find_landmarks(face, &kp, &conf))
    return;

  for (guint k = 0; k < 80; k++) {
    float fx =
        face->rect_params.left + kp[2 * k] * face->rect_params.width / 80.0f;
    float fy = face->rect_params.top +
               kp[2 * k + 1] * face->rect_params.height / 80.0f;
    NvOSD_CircleParams *c = next_circle(dm, frame, batch);
    c->xc = fx;
    c->yc = fy;
    c->radius = 2;
    c->circle_color = (NvOSD_ColorParams){1.0, 0.0, 0.0, 1.0};
    c->has_bg_color = 0;
  }
}

static void process_car(NvDsObjectMeta *obj) {
  for (NvDsMetaList *l_cls = obj->classifier_meta_list; l_cls != NULL;
       l_cls = l_cls->next) {
    NvDsClassifierMeta *cls_meta = (NvDsClassifierMeta *)l_cls->data;
    if (cls_meta->unique_component_id != 4)
      continue;
    NvDsLabelInfo *info = (NvDsLabelInfo *)cls_meta->label_info_list->data;
    g_free(obj->text_params.display_text);
    obj->text_params.x_offset = obj->rect_params.width;
    obj->text_params.display_text = g_strdup_printf("%s", info->result_label);
    obj->rect_params.border_color = (NvOSD_ColorParams){1.0, 0.0, 0.0, 1.0};
  }
}

static GstPadProbeReturn
pgie_src_pad_buffer_probe(GstPad *pad, GstPadProbeInfo *info, gpointer data) {
  GstBuffer *buf = (GstBuffer *)info->data;
  NvDsBatchMeta *batch_meta = gst_buffer_get_nvds_batch_meta(buf);

  for (NvDsMetaList *l_frame = batch_meta->frame_meta_list; l_frame != NULL;
       l_frame = l_frame->next) {
    NvDsFrameMeta *frame_meta = (NvDsFrameMeta *)(l_frame->data);
    NvDsDisplayMeta *display_meta =
        nvds_acquire_display_meta_from_pool(batch_meta);
    draw_zones(&display_meta, frame_meta, batch_meta);

    for (NvDsMetaList *l_obj = frame_meta->obj_meta_list; l_obj != NULL;
         l_obj = l_obj->next) {
      NvDsObjectMeta *obj = (NvDsObjectMeta *)l_obj->data;
      if (is_tracked_person(obj)) {
        process_person(&display_meta, frame_meta, batch_meta, obj);
      } else if (obj->unique_component_id == 2 &&
                 landmark_model == LANDMARKS_FPENET) {
        process_face(&display_meta, frame_meta, batch_meta, obj);
      } else if (obj->class_id == 2 && obj->unique_component_id == 1) {
        process_car(obj);
      }
    }

    nvds_add_display_meta_to_frame(frame_meta, display_meta);
  }

  return GST_PAD_PROBE_OK;
}

static gboolean bus_call(GstBus *bus, GstMessage *msg, gpointer data) {
  GMainLoop *loop = (GMainLoop *)data;
  switch (GST_MESSAGE_TYPE(msg)) {
  case GST_MESSAGE_EOS:
    g_print("End of stream\n");
    g_main_loop_quit(loop);
    break;
  case GST_MESSAGE_ERROR: {
    gchar *debug = NULL;
    GError *error = NULL;
    gst_message_parse_error(msg, &error, &debug);
    g_printerr("ERROR from element %s: %s\n", GST_OBJECT_NAME(msg->src),
               error->message);
    if (debug)
      g_printerr("Error details: %s\n", debug);
    g_free(debug);
    g_error_free(error);
    g_main_loop_quit(loop);
    break;
  }
  default:
    break;
  }
  return TRUE;
}

/* Resolution of the batched frames: nvstreammux scales every source to this
 * size (see docs/LEARNING_PLAN.md, section 6). */
#define MUXER_WIDTH 1280
#define MUXER_HEIGHT 720

int main(int argc, char *argv[]) {
  /* ---- arguments: 1 to MAX_SOURCES RTSP URIs ---- */
  if (argc < 2 || argc - 1 > MAX_SOURCES) {
    g_printerr("Usage: %s <rtsp://...> [<rtsp://...> ...]  (1 to %d sources)\n",
               argv[0], MAX_SOURCES);
    return -1;
  }
  guint num_sources = (guint)(argc - 1);

  /* uris[i] = source i; only rtsp:// is accepted (Smart Record needs RTSP) */
  gchar *uris[MAX_SOURCES] = {NULL};
  for (guint i = 0; i < num_sources; i++) {
    const gchar *arg = argv[i + 1];
    if (!g_str_has_prefix(arg, "rtsp://")) {
      g_printerr("Not an RTSP URI: %s (only rtsp:// sources are supported)\n",
                 arg);
      for (guint j = 0; j < i; j++)
        g_free(uris[j]);
      return -1;
    }
    uris[i] = g_strdup(arg);
  }

  for (guint i = 0; i < num_sources; i++) {
    seen_people[i] = g_hash_table_new(g_direct_hash, g_direct_equal);
    g_print("Source %u: %s\n", i, uris[i]);
  }
  /* object_id (guint64 *) -> entry buf_pts (GstClockTime *); both g_new'd,
   * so the table frees them on remove/destroy */
  for (guint z = 0; z < num_zones; z++)
    entry_times[z] =
        g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
  g_print("Muxer resolution: %dx%d\n", MUXER_WIDTH, MUXER_HEIGHT);

  const gchar *lm = g_getenv("LANDMARKS");
  if (lm && g_strcmp0(lm, "onet") == 0)
    landmark_model = LANDMARKS_ONET;
  else if (lm && g_strcmp0(lm, "fpenet") != 0)
    g_printerr("LANDMARKS=%s unknown (fpenet or onet), using fpenet\n", lm);
  g_print("Landmarks: %s\n",
          landmark_model == LANDMARKS_ONET ? "ONet (plugin)" : "FPENet");

  int current_device = -1;
  cudaGetDevice(&current_device);
  struct cudaDeviceProp prop;
  cudaGetDeviceProperties(&prop, current_device);

  /* where GStreamer finds our own plugin (relative to the repo root, where
     the app is run); a GST_PLUGIN_PATH given on the command line wins */
  g_setenv("GST_PLUGIN_PATH", "plugins/retailcv", FALSE);
  gst_init(&argc, &argv);
  GMainLoop *loop = g_main_loop_new(NULL, FALSE);

  GstElement *pipeline = gst_pipeline_new("pipeline");
  GstElement *streammux =
      gst_element_factory_make("nvstreammux", "stream-muxer");
  GstElement *pgie_people =
      gst_element_factory_make("nvinfer", "primary-vninference-engine");
  GstElement *tracker = gst_element_factory_make("nvtracker", "tracker");
  GstElement *sgie_face =
      gst_element_factory_make("nvinfer", "secondary-vninference-engine");
  /* FPENet only exists in the pipeline when it is the landmark model */
  GstElement *sgie_landmarks =
      landmark_model == LANDMARKS_FPENET
          ? gst_element_factory_make("nvinfer", "landmarks-engine")
          : NULL;
  GstElement *car_color = gst_element_factory_make("nvinfer", "car-color");
  GstCaps *caps = gst_caps_from_string("video/x-raw(memory:NVMM), format=RGBA");
  GstElement *nvvidconvcaps =
      gst_element_factory_make("nvvideoconvert", "nvvideo-converter-caps");
  GstElement *retailcv = gst_element_factory_make("retailcv", "retailcv");
  GstElement *preprocess =
      gst_element_factory_make("nvdspreprocess", "preprocess");
  GstElement *tiler = gst_element_factory_make("nvmultistreamtiler", "nvtiler");
  GstElement *nvosd = gst_element_factory_make("nvdsosd", "nv-onscreendisplay");
  GstElement *nvvidconv =
      gst_element_factory_make("nvvideoconvert", "nvvideo-converter");
  GstElement *sink = NULL;

  if (prop.integrated) {
    sink = gst_element_factory_make("nv3dsink", "nvvideo-renderer");
  } else {
    sink = gst_element_factory_make("nveglglessink", "nvvideo-renderer");
  }

  if (!pipeline || !streammux || !pgie_people || !tracker || !sgie_face ||
      (landmark_model == LANDMARKS_FPENET && !sgie_landmarks) || !caps || !nvvidconvcaps || !car_color || !retailcv ||
      !tiler || !nvvidconv || !nvosd || !sink || !preprocess) {
    g_printerr("One element could not be created. Exiting.\n");
    return -1;
  }

  for (guint i = 0; i < num_sources; i++) {
    gchar name[32];
    g_snprintf(name, sizeof(name), "source-%u", i);
    GstElement *src = gst_element_factory_make("nvurisrcbin", name);
    g_object_set(G_OBJECT(src), "uri", uris[i], "latency", 200, "source-id",
                 (guint)i, "type", 2, "rtsp-reconnect-interval", 10,
                 "smart-record", 2, "smart-rec-dir-path", "clips",
                 "smart-rec-file-prefix", name, "smart-rec-cache", 10,
                 "smart-rec-mode", 1, "smart-rec-default-duration", 20, NULL);
    g_signal_connect(G_OBJECT(src), "pad-added", G_CALLBACK(cb_newpad),
                     streammux);
    g_object_set_data(G_OBJECT(src), "source-index", GUINT_TO_POINTER(i));
    g_signal_connect(G_OBJECT(src), "sr-done", G_CALLBACK(cb_sr_done), NULL);
    sources[i] = src;
    gst_bin_add(GST_BIN(pipeline), src);
  }

  /* live cameras: batch timeout = one frame interval at 15 fps */
  g_object_set(G_OBJECT(streammux), "batch-size", num_sources, "width",
               MUXER_WIDTH, "height", MUXER_HEIGHT, "batched-push-timeout",
               66666, "live-source", TRUE, NULL);

  g_object_set(G_OBJECT(pgie_people), "config-file-path",
               "config/pgie_yolov5.txt", NULL);

  if (sgie_landmarks)
    g_object_set(G_OBJECT(sgie_landmarks), "config-file-path",
                 "config/sgie_fpenet.txt", NULL);

  g_object_set(G_OBJECT(tracker), "ll-lib-file",
               "/opt/nvidia/deepstream/deepstream/lib/"
               "libnvds_nvmultiobjecttracker.so",
               "ll-config-file", "config/tracker/config_tracker_NvDCF_perf.yml",
               "tracker-width", 640, "tracker-height", 384, "gpu-id", 0,
               "display-tracking-id", TRUE, NULL);

  g_object_set(G_OBJECT(sgie_face), "config-file-path",
               "config/sgie_facenet.txt", NULL);

  g_object_set(G_OBJECT(retailcv), "blur", FALSE, "onet",
               landmark_model == LANDMARKS_ONET, "onet-dir", "models/onet",
               NULL);

  g_object_set(car_color, "config-file-path", "config/sgie_carcolor.txt",
               "input-tensor-meta", TRUE, NULL);

  /* grid for up to 4 sources: 1 -> 1x1, 2 -> 1x2, 3-4 -> 2x2 */
  guint tiler_columns = (num_sources == 1) ? 1 : 2;
  guint tiler_rows = (num_sources + tiler_columns - 1) / tiler_columns;
  g_object_set(G_OBJECT(tiler), "rows", tiler_rows, "columns", tiler_columns,
               "width", 1280, "height", 720, NULL);

  g_object_set(G_OBJECT(sink), "sync", FALSE, NULL);

  g_object_set(preprocess, "config-file", "config/preprocess_driveway.txt",
               NULL);

  GstBus *bus = gst_pipeline_get_bus(GST_PIPELINE(pipeline));
  guint bus_watch_id = gst_bus_add_watch(bus, bus_call, loop);
  gst_object_unref(bus);

  gst_bin_add_many(GST_BIN(pipeline), streammux, pgie_people, tracker,
                   sgie_face, nvvidconvcaps, retailcv, tiler, nvvidconv, nvosd,
                   car_color, preprocess, sink, NULL);
  if (sgie_landmarks)
    gst_bin_add(GST_BIN(pipeline), sgie_landmarks);

  /* nvdsosd must come after the tiler: placed before it (on the batch), it
   * drew one camera's objects on the other camera's frame */
  /* retailcv needs RGBA: nvvidconvcaps converts, and the link to retailcv
   * is restricted to RGBA in GPU memory by `caps` */
  /* sgie_face -> [sgie_landmarks ->] preprocess: FPENet only if chosen */
  gboolean linked =
      gst_element_link_many(streammux, pgie_people, tracker, sgie_face, NULL) &&
      (sgie_landmarks
           ? gst_element_link_many(sgie_face, sgie_landmarks, preprocess, NULL)
           : gst_element_link(sgie_face, preprocess)) &&
      gst_element_link_many(preprocess, car_color, nvvidconvcaps, NULL) &&
      gst_element_link_filtered(nvvidconvcaps, retailcv, caps) &&
      gst_element_link_many(retailcv, tiler, nvvidconv, nvosd, sink, NULL);
  gst_caps_unref(caps);
  if (!linked) {
    g_printerr("Elements could not be linked. Exiting.\n");
    return -1;
  }

  g_mkdir_with_parents("clips", 0775);

  g_print("Playing %u source(s)\n", num_sources);
  gst_element_set_state(pipeline, GST_STATE_PLAYING);
  GstPad *inf_pad = gst_element_get_static_pad(car_color, "src");
  gst_pad_add_probe(inf_pad, GST_PAD_PROBE_TYPE_BUFFER,
                    pgie_src_pad_buffer_probe, NULL, NULL);
  gst_object_unref(inf_pad);

  GstPad *draw_pad = gst_element_get_static_pad(nvosd, "sink");
  gst_pad_add_probe(draw_pad, GST_PAD_PROBE_TYPE_BUFFER,
                    osd_sink_pad_buffer_probe, NULL, NULL);
  gst_object_unref(draw_pad);

  g_unix_signal_add(SIGINT, on_sigint, pipeline);
  g_main_loop_run(loop);

  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(GST_OBJECT(pipeline));
  g_source_remove(bus_watch_id);
  g_main_loop_unref(loop);

  for (guint i = 0; i < num_sources; i++) {
    g_hash_table_destroy(seen_people[i]);
    g_free(uris[i]);
  }
  for (guint z = 0; z < num_zones; z++)
    g_hash_table_destroy(entry_times[z]);

  return 0;
}
