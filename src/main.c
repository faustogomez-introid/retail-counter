/*
 * retail-counter - step 0: hello world.
 * Open a saved H.264 video, hardware-decode it, and display it.
 *
 * Pipeline: filesrc ! h264parse ! nvv4l2decoder ! nvvideoconvert ! sink
 * (inference, tracker, probe and counting get added in later steps)
 */
#include <gst/gst.h>
#include <glib.h>
#include <stdio.h>
#include <cuda_runtime_api.h>

/* quit the main loop on EOS or error */
static gboolean
bus_call (GstBus * bus, GstMessage * msg, gpointer data)
{
  GMainLoop *loop = (GMainLoop *) data;
  switch (GST_MESSAGE_TYPE (msg)) {
    case GST_MESSAGE_EOS:
      g_print ("End of stream\n");
      g_main_loop_quit (loop);
      break;
    case GST_MESSAGE_ERROR:{
      GError *error = NULL;
      gchar *debug = NULL;
      gst_message_parse_error (msg, &error, &debug);
      g_printerr ("ERROR from %s: %s\n",
          GST_OBJECT_NAME (msg->src), error->message);
      if (debug)
        g_printerr ("Error details: %s\n", debug);
      g_free (debug);
      g_error_free (error);
      g_main_loop_quit (loop);
      break;
    }
    default:
      break;
  }
  return TRUE;
}

int
main (int argc, char *argv[])
{
  GMainLoop *loop = NULL;
  GstElement *pipeline = NULL, *source = NULL, *parser = NULL,
      *decoder = NULL, *nvvidconv = NULL, *sink = NULL;
  GstBus *bus = NULL;
  guint bus_watch_id;
  int current_device = -1;
  struct cudaDeviceProp prop;

  if (argc != 2) {
    g_printerr ("Usage: %s <h264-file>\n", argv[0]);
    return -1;
  }

  gst_init (&argc, &argv);
  loop = g_main_loop_new (NULL, FALSE);

  /* which GPU kind is this? Integrated (Jetson) vs discrete (x86 + dGPU) */
  cudaGetDevice (&current_device);
  cudaGetDeviceProperties (&prop, current_device);

  /* create elements */
  pipeline  = gst_pipeline_new ("retail-counter-pipeline");
  source    = gst_element_factory_make ("filesrc", "file-source");
  parser    = gst_element_factory_make ("h264parse", "h264-parser");
  decoder   = gst_element_factory_make ("nvv4l2decoder", "nvv4l2-decoder");
  nvvidconv = gst_element_factory_make ("nvvideoconvert", "nv-videoconvert");
  sink      = gst_element_factory_make (prop.integrated ? "nv3dsink" : "nveglglessink",
                                        "display-sink");

  if (!pipeline || !source || !parser || !decoder || !nvvidconv || !sink) {
    g_printerr ("One element could not be created. Exiting.\n");
    return -1;
  }

  /* point the source at the file named on the command line */
  g_object_set (G_OBJECT (source), "location", argv[1], NULL);

  /* put everything in the pipeline and link it in order */
  gst_bin_add_many (GST_BIN (pipeline),
      source, parser, decoder, nvvidconv, sink, NULL);

  if (!gst_element_link_many (source, parser, decoder, nvvidconv, sink, NULL)) {
    g_printerr ("Elements could not be linked. Exiting.\n");
    return -1;
  }

  /* watch the bus for EOS/error */
  bus = gst_pipeline_get_bus (GST_PIPELINE (pipeline));
  bus_watch_id = gst_bus_add_watch (bus, bus_call, loop);
  gst_object_unref (bus);

  g_print ("Playing %s\n", argv[1]);
  gst_element_set_state (pipeline, GST_STATE_PLAYING);
  g_main_loop_run (loop);

  gst_element_set_state (pipeline, GST_STATE_NULL);
  g_source_remove (bus_watch_id);
  gst_object_unref (GST_OBJECT (pipeline));
  g_main_loop_unref (loop);
  return 0;
}
