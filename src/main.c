#include "gst/gstbin.h"
#include "gst/gstbuffer.h"
#include "gst/gstbus.h"
#include "gst/gstcaps.h"
#include "gst/gstelement.h"
#include "gst/gstelementfactory.h"
#include "gst/gstmessage.h"
#include "gst/gstobject.h"
#include "gst/gstpad.h"
#include "gst/gstpipeline.h"
#include "gst/gststructure.h"
#include "gst/gstutils.h"
#include "gstnvdsmeta.h"
#include "nvds_roi_meta.h"
#include "nvdsmeta.h"
#include <cuda_runtime_api.h>
#include <gst/gst.h>
#include <gst/rtsp-server/rtsp-server.h>
#include <string.h>
#include <unistd.h>

static GHashTable *seen_people;

static void cb_newpad(GstElement *decodebin, GstPad *decoder_src_pad,
                      gpointer data) {
  GstCaps *caps = gst_pad_get_current_caps(decoder_src_pad);
  const GstStructure *str = gst_caps_get_structure(caps, 0);
  const gchar *name = gst_structure_get_name(str);

  if (!strncmp(name, "video", 5)) {
    GstElement *streammux = (GstElement *)data;
    GstPad *sinkpad = gst_element_get_request_pad(streammux, "sink_0");
    if (!sinkpad || gst_pad_link(decoder_src_pad, sinkpad) != GST_PAD_LINK_OK) {
      g_printerr("Failed to link to stream muxer.\n");
    }
    if (sinkpad) {
      gst_object_unref(sinkpad);
    }
    gst_caps_unref(caps);
  }
}

static GstPadProbeReturn
pgie_src_pad_buffer_probe(GstPad *pad, GstPadProbeInfo *info, gpointer data) {
  GstBuffer *buf = (GstBuffer *)info->data;
  NvDsBatchMeta *batch_meta = gst_buffer_get_nvds_batch_meta(buf);

  for (NvDsMetaList *l_frame = batch_meta->frame_meta_list; l_frame != NULL;
       l_frame = l_frame->next) {
    NvDsFrameMeta *frame_meta = (NvDsFrameMeta *)(l_frame->data);
    for (NvDsMetaList *l_obj = frame_meta->obj_meta_list; l_obj != NULL;
         l_obj = l_obj->next) {
      NvDsObjectMeta *obj = (NvDsObjectMeta *)l_obj->data;
      if (obj->unique_component_id == 1 &&
          obj->object_id != UNTRACKED_OBJECT_ID) {
        gpointer key = GSIZE_TO_POINTER(obj->object_id);
        if (!g_hash_table_contains(seen_people, key)) {
          g_hash_table_add(seen_people, key);
          g_print("new person id=%" G_GUINT64_FORMAT " (total %u)\n",
                  obj->object_id, g_hash_table_size(seen_people));
        }
      }
    }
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

static gboolean parse_positive_int(const gchar *str, gint *out_val) {
  char *endptr = NULL;
  errno = 0;
  long val = strtol(str, &endptr, 10);

  if (errno != 0 || endptr == str || *endptr != '\0' || val <= 0 ||
      val > G_MAXINT) {
    return FALSE;
  }

  *out_val = (gint)val;
  return TRUE;
}

int main(int argc, char *argv[]) {
  gint width = 1280;
  gint height = 720;

  if (argc < 2 || argc == 3 || argc > 4) {
    g_printerr("Usage: %s <URI or file> [<width> <height>]\n", argv[0]);
    return -1;
  }

  if (argc == 4) {
    if (!parse_positive_int(argv[2], &width) ||
        !parse_positive_int(argv[3], &height)) {
      g_printerr("Error: width and height must be positive integers.\n");
      return -1;
    }
  }

  g_print("Using resolution: %dx%d\n", width, height);

  if (argc < 2) {
    g_printerr("Usage: %s <URI or file path>\n", argv[0]);
    return -1;
  }

  seen_people = g_hash_table_new(g_direct_hash, g_direct_equal);

  gchar *uri = NULL;
  if (gst_uri_is_valid(argv[1])) {
    uri = g_strdup(argv[1]);
  } else {
    uri = gst_filename_to_uri(argv[1], NULL);
  }

  if (!uri) {
    g_printerr("Invalid URI or file path: %s\n", argv[1]);
    return -1;
  }

  int current_device = -1;
  cudaGetDevice(&current_device);
  struct cudaDeviceProp prop;
  cudaGetDeviceProperties(&prop, current_device);

  gst_init(&argc, &argv);
  GMainLoop *loop = g_main_loop_new(NULL, FALSE);

  GstElement *pipeline = gst_pipeline_new("pipeline");
  GstElement *source =
      gst_element_factory_make("uridecodebin", "uri-decode-bin");
  GstElement *streammux =
      gst_element_factory_make("nvstreammux", "stream-muxer");
  GstElement *pgie_people =
      gst_element_factory_make("nvinfer", "primary-vninference-engine");
  GstElement *tracker = gst_element_factory_make("nvtracker", "tracker");
  GstElement *sgie_face =
      gst_element_factory_make("nvinfer", "secondary-vninference-engine");
  GstElement *nvosd = gst_element_factory_make("nvdsosd", "nv-onscreendisplay");
  GstElement *nvvidconv =
      gst_element_factory_make("nvvideoconvert", "nvvideo-converter");
  GstElement *sink = NULL;

  if (prop.integrated) {
    sink = gst_element_factory_make("nv3dsink", "nvvideo-renderer");
  } else {
    sink = gst_element_factory_make("nveglglessink", "nvvideo-renderer");
  }

  if (!pipeline || !source || !streammux || !pgie_people || !tracker ||
      !sgie_face || !nvvidconv || !nvosd || !sink) {
    g_printerr("One element could not be created. Exiting.\n");
    return -1;
  }

  g_object_set(G_OBJECT(source), "uri", uri, NULL);

  g_object_set(G_OBJECT(streammux), "batch-size", 1, "width", width, "height",
               height, "batched-push-timeout", 40000, "live-source", 0, NULL);

  g_object_set(G_OBJECT(pgie_people), "config-file-path",
               "config/pgie_peoplenet.txt", NULL);

  g_object_set(
      G_OBJECT(tracker), "ll-lib-file",
      "/opt/nvidia/deepstream/deepstream/lib/libnvds_nvmultiobjecttracker.so",
      "ll-config-file", "config/tracker/congif_tracker_NvDFC_perf.yaml)",
      "tracker-width", width, "tracker-height", height, "gpu-id", 0,
      "display-tracking-id", TRUE, NULL);

  g_object_set(G_OBJECT(sgie_face), "config-file-path",
               "config/sgie_facenet.txt", NULL);

  g_signal_connect(G_OBJECT(source), "pad-added", G_CALLBACK(cb_newpad),
                   streammux);

  GstBus *bus = gst_pipeline_get_bus(GST_PIPELINE(pipeline));
  guint bus_watch_id = gst_bus_add_watch(bus, bus_call, loop);
  gst_object_unref(bus);

  gst_bin_add_many(GST_BIN(pipeline), source, streammux, pgie_people, tracker,
                   sgie_face, nvvidconv, nvosd, sink, NULL);

  if (!gst_element_link_many(streammux, pgie_people, tracker, sgie_face,
                             nvvidconv, nvosd, sink, NULL)) {
    g_printerr("Elements could not be linked. Exiting.\n");
    return -1;
  }

  g_print("Playing URI: %s\n", argv[1]);
  gst_element_set_state(pipeline, GST_STATE_PLAYING);
  GstPad *inf_pad = gst_element_get_static_pad(sgie_face, "src");
  gst_pad_add_probe(inf_pad, GST_PAD_PROBE_TYPE_BUFFER,
                    pgie_src_pad_buffer_probe, NULL, NULL);
  gst_object_unref(inf_pad);
  g_main_loop_run(loop);

  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(GST_OBJECT(pipeline));
  g_source_remove(bus_watch_id);
  g_main_loop_unref(loop);

  return 0;
}
