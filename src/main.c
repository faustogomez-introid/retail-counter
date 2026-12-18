
#include "gst-nvdssr.h"
#include "gst/gstbin.h"
#include "gst/gstbuffer.h"
#include "gst/gstbus.h"
#include "gst/gstcaps.h"
#include "gst/gstclock.h"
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
#include "nvbufsurface.h"
#include "nvds_obj_encode.h"
#include "nvds_roi_meta.h"
#include "nvdsmeta.h"
#include "nvll_osd_struct.h"
#include <cuda_runtime_api.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <gst/gst.h>
#include <gst/rtsp-server/rtsp-server.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define MAX_SOURCES 4
#define CLIP_BEFORE_S 5
#define CLIP_AFTER_S 10

/* JPEG thumbnails of new people (nvds_obj_enc). Disabled: together with
 * Smart Record it used up 3-4 GB of memory in seconds and froze the Jetson
 * (see docs/LEARNING_PLAN.md, section 9). Set to 1 to turn them back on. */
#define THUMBNAILS 0

static GHashTable *seen_people[MAX_SOURCES];
static GstElement *sources[MAX_SOURCES];
static GHashTable *entry_times[MAX_SOURCES];

int pts[][2] = {{200, 200}, {500, 150}, {600, 400}, {250, 450}};
int num_pts = 4;

static gboolean is_inside_polygon(gfloat px, gfloat py) {
  gboolean inside = FALSE;
  for (int i = 0, j = num_pts - 1; i < num_pts; j = i++) {
    gfloat xi = (gfloat)pts[i][0], yi = (gfloat)pts[i][1];
    gfloat xj = (gfloat)pts[j][0], yj = (gfloat)pts[j][1];

    if (((yi > py) != (yj > py)) &&
        (px < (xj - xi) * (py - yi) / (yj - yi + 1e-6f) + xi)) {
      inside = !inside;
    }
  }
  return inside;
}

#define NVDS_USER_POLYGON_DWELL_META                                           \
  (nvds_get_user_meta_type((gchar *)"NVIDIA.USER.POLYGON_DWELL"))

typedef struct _PolygonPoint {
  gfloat x;
  gfloat y;
} PolygonPoint;

typedef struct PolygonDwellMeta {
  gboolean is_inside;
  gdouble dwell_time_sec;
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
    g_print("clip saved: %s (%.1f s)\n", to, info->duration / 1000.0);
  else
    g_printerr("clip saved as %s (rename failed)\n", from);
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
  gst_element_send_event(GST_ELEMENT(data), gst_event_new_eos());
  return G_SOURCE_REMOVE;
}

static GstPadProbeReturn
pgie_src_pad_buffer_probe(GstPad *pad, GstPadProbeInfo *info, gpointer data) {
  GstBuffer *buf = (GstBuffer *)info->data;
  NvDsBatchMeta *batch_meta = gst_buffer_get_nvds_batch_meta(buf);

#if THUMBNAILS
  NvDsObjEncCtxHandle enc_ctx = (NvDsObjEncCtxHandle)data;
  GstMapInfo inmap = GST_MAP_INFO_INIT;
  if (!gst_buffer_map(buf, &inmap, GST_MAP_READ))
    return GST_PAD_PROBE_OK;
  NvBufSurface *surface = (NvBufSurface *)inmap.data;
  gboolean queued = FALSE;
#endif

  for (NvDsMetaList *l_frame = batch_meta->frame_meta_list; l_frame != NULL;
       l_frame = l_frame->next) {
    NvDsFrameMeta *frame_meta = (NvDsFrameMeta *)(l_frame->data);
    guint src = frame_meta->source_id;

    if (src == 0) {
      NvDsDisplayMeta *display_meta =
          nvds_acquire_display_meta_from_pool(batch_meta);
      display_meta->num_lines = num_pts;
      for (int i = 0; i < num_pts; i++) {
        int next = (i + 1) % num_pts;
        NvOSD_LineParams *line = &display_meta->line_params[i];
        line->x1 = pts[i][0];
        line->y1 = pts[i][1];
        line->x2 = pts[next][0];
        line->y2 = pts[next][1];
        line->line_width = 3;
        line->line_color = (NvOSD_ColorParams){0.0, 1.0, 0.0, 1.0};
      }

      nvds_add_display_meta_to_frame(frame_meta, display_meta);
    }

    for (NvDsMetaList *l_obj = frame_meta->obj_meta_list; l_obj != NULL;
         l_obj = l_obj->next) {
      NvDsObjectMeta *obj = (NvDsObjectMeta *)l_obj->data;
      if (obj->unique_component_id == 1 &&
          obj->object_id != UNTRACKED_OBJECT_ID) {
        gpointer key = GSIZE_TO_POINTER(obj->object_id);
        if (!g_hash_table_contains(seen_people[src], key)) {
          g_hash_table_add(seen_people[src], key);
          g_print("source %u new person id=%" G_GUINT64_FORMAT " (total %u)\n",
                  src, obj->object_id, g_hash_table_size(seen_people[src]));
#if THUMBNAILS
          NvDsObjEncUsrArgs user_data = {0};
          user_data.saveImg = TRUE;
          user_data.attachUsrMeta = TRUE;
          user_data.scaleImg = FALSE;
          user_data.quality = 85;
          snprintf(user_data.fileNameImg, sizeof(user_data.fileNameImg),
                   "thumbs/src%u_id%" G_GUINT64_FORMAT ".jpg", src,
                   obj->object_id);
          nvds_obj_enc_process(enc_ctx, &user_data, surface, obj, frame_meta);
          queued = true;
#endif
          gboolean busy = FALSE;
          g_object_get(G_OBJECT(sources[src]), "smart-rec-status", &busy, NULL);
          if (busy) {
            g_print("source %u: id %" G_GUINT64_FORMAT
                    " is in the clip being recorded\n",
                    src, obj->object_id);
          } else {
            NvDsSRSessionId session = 0;
            g_signal_emit_by_name(sources[src], "start-sr", &session,
                                  CLIP_BEFORE_S, CLIP_AFTER_S,
                                  GSIZE_TO_POINTER(obj->object_id));
          }
        }
      }

      if (obj->class_id == 0 && src == 0 && obj->unique_component_id == 1 &&
          obj->object_id != UNTRACKED_OBJECT_ID) {
        gfloat foot_x = obj->rect_params.left + (obj->rect_params.width * 0.5f);
        gfloat foot_y = obj->rect_params.top + obj->rect_params.height;

        gboolean inside = is_inside_polygon(foot_x, foot_y);
        gdouble dwell_sec = 0.0;
        guint64 obj_id = obj->object_id;

        if (inside) {
          GstClockTime *start_pts =
              (GstClockTime *)g_hash_table_lookup(entry_times[src], &obj_id);

          if (!start_pts) {
            guint64 *key = g_new(guint64, 1);
            *key = obj_id;

            start_pts = g_new(GstClockTime, 1);
            *start_pts = frame_meta->buf_pts;

            g_hash_table_insert(entry_times[src], key, start_pts);
          }

          if (GST_CLOCK_TIME_IS_VALID(frame_meta->buf_pts) &&
              frame_meta->buf_pts >= *start_pts) {
            dwell_sec =
                (gdouble)(frame_meta->buf_pts - *start_pts) / GST_SECOND;
          }
        } else {
          g_hash_table_remove(entry_times[src], &obj_id);
        }

        NvDsUserMeta *user_meta = nvds_acquire_user_meta_from_pool(batch_meta);
        PolygonDwellMeta *dwell_meta = g_new0(PolygonDwellMeta, 1);
        dwell_meta->is_inside = inside;
        dwell_meta->dwell_time_sec = dwell_sec;

        user_meta->user_meta_data = (gpointer)dwell_meta;
        user_meta->base_meta.meta_type = NVDS_USER_POLYGON_DWELL_META;
        user_meta->base_meta.copy_func = copy_dwell_meta;
        user_meta->base_meta.release_func = release_dwell_meta;

        nvds_add_user_meta_to_obj(obj, user_meta);
      }
    }
  }

#if THUMBNAILS
  if (queued)
    nvds_obj_enc_finish(enc_ctx);
  gst_buffer_unmap(buf, &inmap);
#endif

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
    /* object_id (guint64 *) -> entry buf_pts (GstClockTime *); both g_new'd,
     * so the table frees them on remove/destroy */
    entry_times[i] =
        g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
    g_print("Source %u: %s\n", i, uris[i]);
  }
  g_print("Muxer resolution: %dx%d\n", MUXER_WIDTH, MUXER_HEIGHT);

  int current_device = -1;
  cudaGetDevice(&current_device);
  struct cudaDeviceProp prop;
  cudaGetDeviceProperties(&prop, current_device);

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
      !tiler || !nvvidconv || !nvosd || !sink) {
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

  g_object_set(
      G_OBJECT(tracker), "ll-lib-file",
      "/opt/nvidia/deepstream/deepstream/lib/libnvds_nvmultiobjecttracker.so",
      "ll-config-file", "config/tracker/config_tracker_NvDCF_perf.yml",
      "tracker-width", 640, "tracker-height", 384, "gpu-id", 0,
      "display-tracking-id", TRUE, NULL);

  g_object_set(G_OBJECT(sgie_face), "config-file-path",
               "config/sgie_facenet.txt", NULL);

  /* grid for up to 4 sources: 1 -> 1x1, 2 -> 1x2, 3-4 -> 2x2 */
  guint tiler_columns = (num_sources == 1) ? 1 : 2;
  guint tiler_rows = (num_sources + tiler_columns - 1) / tiler_columns;
  g_object_set(G_OBJECT(tiler), "rows", tiler_rows, "columns", tiler_columns,
               "width", 1280, "height", 720, NULL);

  g_object_set(G_OBJECT(sink), "sync", FALSE, NULL);

  GstBus *bus = gst_pipeline_get_bus(GST_PIPELINE(pipeline));
  guint bus_watch_id = gst_bus_add_watch(bus, bus_call, loop);
  gst_object_unref(bus);

  gst_bin_add_many(GST_BIN(pipeline), streammux, pgie_people, tracker,
                   sgie_face, tiler, nvvidconv, nvosd, sink, NULL);

  if (!gst_element_link_many(streammux, pgie_people, tracker, sgie_face, tiler,
                             nvvidconv, nvosd, sink, NULL)) {
    g_printerr("Elements could not be linked. Exiting.\n");
    return -1;
  }

#if THUMBNAILS
  NvDsObjEncCtxHandle enc_ctx = nvds_obj_enc_create_context(0);
  if (!enc_ctx) {
    g_printerr("Could not create the JPEG encoder context.\n");
    return -1;
  }
  g_mkdir_with_parents("thumbs", 0775);
#else
  gpointer enc_ctx = NULL; /* probe data, unused without thumbnails */
#endif
  g_mkdir_with_parents("clips", 0775);

  g_print("Playing %u source(s)\n", num_sources);
  gst_element_set_state(pipeline, GST_STATE_PLAYING);
  GstPad *inf_pad = gst_element_get_static_pad(sgie_face, "src");
  gst_pad_add_probe(inf_pad, GST_PAD_PROBE_TYPE_BUFFER,
                    pgie_src_pad_buffer_probe, enc_ctx, NULL);
  gst_object_unref(inf_pad);

  g_unix_signal_add(SIGINT, on_sigint, pipeline);
  g_main_loop_run(loop);

  gst_element_set_state(pipeline, GST_STATE_NULL);
#if THUMBNAILS
  nvds_obj_enc_destroy_context(enc_ctx);
#endif
  gst_object_unref(GST_OBJECT(pipeline));
  g_source_remove(bus_watch_id);
  g_main_loop_unref(loop);

  for (guint i = 0; i < num_sources; i++) {
    g_hash_table_destroy(seen_people[i]);
    g_hash_table_destroy(entry_times[i]);
    g_free(uris[i]);
  }

  return 0;
}
