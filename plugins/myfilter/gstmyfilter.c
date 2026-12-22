/* normally defined by the build system; GST_PLUGIN_DEFINE needs them */
#include "gst/gstbuffer.h"
#include "gst/gstcaps.h"
#include "gst/gstelement.h"
#include "gst/gstelementfactory.h"
#include "gst/gstevent.h"
#include "gst/gstinfo.h"
#include "gst/gstobject.h"
#include "gst/gstpad.h"
#include "gst/gstpadtemplate.h"
#include "gst/gstplugin.h"
#include "gst/gstpluginfeature.h"
#include "gst/gstversion.h"
#define PACKAGE "myfilter"
#define VERSION "1.0"

#include "gstmyfilter.h"

/* property ids: PROP_0 is reserved by GObject */
enum { PROP_0, PROP_SILENT };

static GstStaticPadTemplate sink_factory = GST_STATIC_PAD_TEMPLATE(
    "sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS("ANY"));

static GstStaticPadTemplate src_factory = GST_STATIC_PAD_TEMPLATE(
    "src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS("ANY"));

/* generates gst_my_filter_get_type() and the parent_class pointer;
 * "inherits" from GstElement*/
G_DEFINE_TYPE(GstMyFilter, gst_my_filter, GST_TYPE_ELEMENT);

static void gst_my_filter_set_property(GObject *object, guint prop_id,
                                       const GValue *value, GParamSpec *pspec);
static void gst_my_filter_get_property(GObject *object, guint prop_id,
                                       GValue *value, GParamSpec *pspec);
static gboolean gst_my_filter_sink_event(GstPad *pad, GstObject *parent,
                                         GstEvent *event);
static GstFlowReturn gst_my_filter_chain(GstPad *pad, GstObject *parent,
                                         GstBuffer *buf);

/* once per type: properties, metadata, pad templates */
static void gst_my_filter_class_init(GstMyFilterClass *klass) {
  GObjectClass *gobject_class = G_OBJECT_CLASS(klass);
  GstElementClass *element_class = GST_ELEMENT_CLASS(klass);

  gobject_class->set_property = gst_my_filter_set_property;
  gobject_class->get_property = gst_my_filter_get_property;

  g_object_class_install_property(
      gobject_class, PROP_SILENT,
      g_param_spec_boolean("silent", "Silent", "Don't print buffer counts",
                           FALSE, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

  gst_element_class_set_static_metadata(
      element_class, "My filter", "Filter/Example",
      "Passes buffers thorugh and counts them", "Fausto Gomez");

  gst_element_class_add_pad_template(element_class,
                                     gst_static_pad_template_get(&src_factory));
  gst_element_class_add_pad_template(
      element_class, gst_static_pad_template_get(&sink_factory));
}

/* once per elemeent created: makethe pads, set defaults */
static void gst_my_filter_init(GstMyFilter *filter) {
  filter->sinkpad = gst_pad_new_from_static_template(&sink_factory, "sink");
  gst_pad_set_event_function(filter->sinkpad,
                             GST_DEBUG_FUNCPTR(gst_my_filter_sink_event));
  gst_pad_set_chain_function(filter->sinkpad,
                             GST_DEBUG_FUNCPTR(gst_my_filter_chain));
  GST_PAD_SET_PROXY_CAPS(filter->sinkpad);
  gst_element_add_pad(GST_ELEMENT(filter), filter->sinkpad);

  filter->srcpad = gst_pad_new_from_static_template(&src_factory, "src");
  GST_PAD_SET_PROXY_CAPS(filter->srcpad);
  gst_element_add_pad(GST_ELEMENT(filter), filter->srcpad);

  filter->silent = FALSE;
  filter->count = 0;
}

static void gst_my_filter_set_property(GObject *object, guint prop_id,
                                       const GValue *value, GParamSpec *pspec) {
  GstMyFilter *filter = GST_MY_FILTER(object);

  switch (prop_id) {
  case PROP_SILENT:
    filter->silent = g_value_get_boolean(value);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
    break;
  }
}

static void gst_my_filter_get_property(GObject *object, guint prop_id,
                                       GValue *value, GParamSpec *pspec) {
  GstMyFilter *filter = GST_MY_FILTER(object);

  switch (prop_id) {
  case PROP_SILENT:
    g_value_set_boolean(value, filter->silent);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
    break;
  }
}

/* events arriving on the sink pad (caps, segment, EOS, ...) */
static gboolean gst_my_filter_sink_event(GstPad *pad, GstObject *parent,
                                         GstEvent *event) {
  GstMyFilter *filter = GST_MY_FILTER(parent);

  if (GST_EVENT_TYPE(event) == GST_EVENT_EOS && !filter->silent)
    g_print("myfilter: EOS after %" G_GUINT64_FORMAT " buffers\n",
            filter->count);

  /* deafult handling forwards the event downstream */
  return gst_pad_event_default(pad, parent, event);
}

/* every buffer: count it, push it unchanged*/
static GstFlowReturn gst_my_filter_chain(GstPad *pad, GstObject *parent,
                                         GstBuffer *buf) {
  GstMyFilter *filter = GST_MY_FILTER(parent);

  filter->count++;
  if (!filter->silent && filter->count % 100 == 0)
    g_print("myfilter: %" G_GUINT64_FORMAT " buffers\n", filter->count);

  return gst_pad_push(filter->srcpad, buf);
}

/* called when the .so is loaded: register the element by name */
static gboolean plugin_init(GstPlugin *plugin) {
  return gst_element_register(plugin, "myfilter", GST_RANK_NONE,
                              GST_TYPE_MY_FILTER);
}

/* plugin name "myfilter" must match the file name libgstmyfilter.so */
GST_PLUGIN_DEFINE(GST_VERSION_MAJOR, GST_VERSION_MINOR, myfilter,
                  "My filter plugin", plugin_init, VERSION, "LGPL", PACKAGE,
                  "https://gstreamer.freedesktop.org/");
