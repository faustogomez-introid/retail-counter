#define PACKAGE "retailcv"
#define VERSION "1.0"

#include "gstretailcv.h"
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>
#include <opencv2/imgproc.hpp>

enum { PROP_0, PROP_SILENT, PROP_PGIE_ID, PROP_BLUR };

#define RETAILCV_CAPS "video/x-raw(memory:NVMM), format=(string)RGBA"
#define PARAM_FLAGS (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)

static GstStaticPadTemplate sink_factory = GST_STATIC_PAD_TEMPLATE(
    "sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS(RETAILCV_CAPS));

static GstStaticPadTemplate src_factory = GST_STATIC_PAD_TEMPLATE(
    "src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS(RETAILCV_CAPS));

G_DEFINE_TYPE(GstRetailCv, gst_retailcv, GST_TYPE_BASE_TRANSFORM);

static void gst_retailcv_set_property(GObject *object, guint prop_id,
                                      const GValue *value, GParamSpec *pspec);
static void gst_retailcv_get_property(GObject *object, guint prop_id,
                                      GValue *value, GParamSpec *pspec);
static gboolean gst_retailcv_start(GstBaseTransform *trans);
static gboolean gst_retailcv_sink_event(GstBaseTransform *trans, GstEvent *buf);
static GstFlowReturn gst_retailcv_transform_ip(GstBaseTransform *trans,
                                               GstBuffer *buf);

static void gst_retailcv_class_init(GstRetailCvClass *klass) {
  GObjectClass *gobject_class = G_OBJECT_CLASS(klass);
  GstElementClass *element_class = GST_ELEMENT_CLASS(klass);
  GstBaseTransformClass *trans_class = GST_BASE_TRANSFORM_CLASS(klass);

  gobject_class->set_property = gst_retailcv_set_property;
  gobject_class->get_property = gst_retailcv_get_property;

  g_object_class_install_property(
      gobject_class, PROP_SILENT,
      g_param_spec_boolean("silent", "Silent", "Don't print buffer counts",
                           FALSE, PARAM_FLAGS));

  g_object_class_install_property(
      gobject_class, PROP_PGIE_ID,
      g_param_spec_uint(
          "gie-id", "GIE id",
          "Count objects made by the nvinfer with this gie-unique-id", 0,
          G_MAXUINT, 2, PARAM_FLAGS));

  g_object_class_install_property(
      gobject_class, PROP_BLUR,
      g_param_spec_boolean("blur", "Blur", "Blur the object from gie-id", FALSE,
                           PARAM_FLAGS));

  gst_element_class_set_static_metadata(
      element_class, "Retail CV", "Filter/Video",
      "Counts Deepstream objects per batch", "Fausto Gomez");

  gst_element_class_add_pad_template(element_class,
                                     gst_static_pad_template_get(&src_factory));
  gst_element_class_add_pad_template(
      element_class, gst_static_pad_template_get(&sink_factory));

  trans_class->start = GST_DEBUG_FUNCPTR(gst_retailcv_start);
  trans_class->sink_event = GST_DEBUG_FUNCPTR(gst_retailcv_sink_event);
  trans_class->transform_ip = GST_DEBUG_FUNCPTR(gst_retailcv_transform_ip);
}

static void gst_retailcv_init(GstRetailCv *self) {
  GstBaseTransform *trans = GST_BASE_TRANSFORM(self);

  gst_base_transform_set_in_place(trans, TRUE);
  gst_base_transform_set_passthrough(trans, TRUE);

  self->silent = FALSE;
  self->count = 0;
  self->gie_id = 2;
  self->blur = FALSE;
}

static void gst_retailcv_set_property(GObject *object, guint prop_id,
                                      const GValue *value, GParamSpec *pspec) {
  GstRetailCv *self = GST_RETAILCV(object);

  switch (prop_id) {
  case PROP_SILENT:
    self->silent = g_value_get_boolean(value);
    break;
  case PROP_PGIE_ID:
    self->gie_id = g_value_get_uint(value);
    break;
  case PROP_BLUR:
    self->blur = g_value_get_boolean(value);
    /* blurring writes pixels: no longer passthrough */
    gst_base_transform_set_passthrough(GST_BASE_TRANSFORM(self), !self->blur);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
    break;
  }
}

static void gst_retailcv_get_property(GObject *object, guint prop_id,
                                      GValue *value, GParamSpec *pspec) {
  GstRetailCv *self = GST_RETAILCV(object);

  switch (prop_id) {
  case PROP_SILENT:
    g_value_set_boolean(value, self->silent);
    break;
  case PROP_PGIE_ID:
    g_value_set_uint(value, self->gie_id);
    break;
    g_value_set_boolean(value, self->blur);
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
    break;
  }
}

static gboolean gst_retailcv_start(GstBaseTransform *trans) {
  GstRetailCv *self = GST_RETAILCV(trans);
  self->count = 0;
  return TRUE;
}

static gboolean gst_retailcv_sink_event(GstBaseTransform *trans,
                                        GstEvent *event) {
  GstRetailCv *self = GST_RETAILCV(trans);

  if (GST_EVENT_TYPE(event) == GST_EVENT_EOS && !self->silent)
    g_print("retailcv: EOS after %" G_GUINT64_FORMAT " buffers\n", self->count);

  return GST_BASE_TRANSFORM_CLASS(gst_retailcv_parent_class)
      ->sink_event(trans, event);
}

static void blur_frame(GstRetailCv *self, NvBufSurface *surface,
                       NvDsFrameMeta *frame) {
  guint idx = frame->batch_id;
  NvBufSurfaceParams *params = &surface->surfaceList[idx];

  if (NvBufSurfaceMap(surface, idx, 0, NVBUF_MAP_READ_WRITE) != 0) {
    GST_WARNING_OBJECT(self, "NvBufSurfaceMap failed");
    return;
  }
  NvBufSurfaceSyncForCpu(surface, idx, 0);

  cv::Mat image(params->height, params->width, CV_8UC4,
                params->mappedAddr.addr[0], params->pitch);
  cv::Rect bounds(0, 0, image.cols, image.rows);

  for (NvDsMetaList *l_obj = frame->obj_meta_list; l_obj != NULL;
       l_obj = l_obj->next) {
    NvDsObjectMeta *obj = (NvDsObjectMeta *)l_obj->data;
    if (obj->unique_component_id != (gint)self->gie_id)
      continue;

    cv::Rect box((int)obj->rect_params.left, (int)obj->rect_params.top,
                 (int)obj->rect_params.width, (int)obj->rect_params.height);
    box &= bounds;
    if (box.area() == 0)
      continue;

    cv::Mat roi = image(box);
    cv::GaussianBlur(roi, roi, cv::Size(0, 0), box.width / 6.0 + 1.0);
  }

  NvBufSurfaceSyncForDevice(surface, idx, 0);
  NvBufSurfaceUnMap(surface, idx, 0);
}

static GstFlowReturn gst_retailcv_transform_ip(GstBaseTransform *trans,
                                               GstBuffer *buf) {
  GstRetailCv *self = GST_RETAILCV(trans);

  NvDsBatchMeta *batch_meta = gst_buffer_get_nvds_batch_meta(buf);
  if (!batch_meta) {
    GST_WARNING_OBJECT(self, "buffer without NvDsBatchMeta, skipped");
    return GST_FLOW_OK;
  }

  NvBufSurface *surface = NULL;
  GstMapInfo map;
  if (self->blur) {
    if (!gst_buffer_map(buf, &map, GST_MAP_READWRITE)) {
      GST_ELEMENT_ERROR(self, STREAM, FAILED, ("could not map buffers"),
                        (NULL));
      return GST_FLOW_ERROR;
    }
    surface = (NvBufSurface *)map.data;
  }

  guint objects = 0;
  for (NvDsMetaList *l_frame = batch_meta->frame_meta_list; l_frame != NULL;
       l_frame = l_frame->next) {
    NvDsFrameMeta *frame = (NvDsFrameMeta *)l_frame->data;
    if (surface && frame->obj_meta_list != NULL)
      blur_frame(self, surface, frame);
    for (NvDsMetaList *l_obj = frame->obj_meta_list; l_obj != NULL;
         l_obj = l_obj->next) {
      NvDsObjectMeta *obj = (NvDsObjectMeta *)l_obj->data;
      if (obj->unique_component_id == (gint)self->gie_id)
        objects++;
    }
  }

  if (surface)
    gst_buffer_unmap(buf, &map);

  self->count++;
  if (!self->silent && self->count % 100 == 0)
    g_print("retailcv: %" G_GUINT64_FORMAT " buffers\n", self->count);

  return GST_FLOW_OK;
}

static gboolean plugin_init(GstPlugin *plugin) {
  return gst_element_register(plugin, "retailcv", GST_RANK_NONE,
                              GST_TYPE_RETAILCV);
}

GST_PLUGIN_DEFINE(GST_VERSION_MAJOR, GST_VERSION_MINOR, retailcv,
                  "Retail counter CV plugin", plugin_init, VERSION, "LGPL",
                  PACKAGE, "https://gstreamer.freedesktop.org/")
