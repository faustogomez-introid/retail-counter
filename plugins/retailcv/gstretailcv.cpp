#define PACKAGE "retailcv"
#define VERSION "1.0"

#include "gstretailcv.h"
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>
#include <opencv2/dnn.hpp>
#include <opencv2/imgproc.hpp>

enum { PROP_0, PROP_SILENT, PROP_PGIE_ID, PROP_BLUR, PROP_ONET, PROP_ONET_DIR };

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
static void gst_retailcv_finalize(GObject *object);
static gboolean gst_retailcv_start(GstBaseTransform *trans);
static gboolean gst_retailcv_stop(GstBaseTransform *trans);
static gboolean gst_retailcv_sink_event(GstBaseTransform *trans, GstEvent *buf);
static GstFlowReturn gst_retailcv_transform_ip(GstBaseTransform *trans,
                                               GstBuffer *buf);

static void gst_retailcv_class_init(GstRetailCvClass *klass) {
  GObjectClass *gobject_class = G_OBJECT_CLASS(klass);
  GstElementClass *element_class = GST_ELEMENT_CLASS(klass);
  GstBaseTransformClass *trans_class = GST_BASE_TRANSFORM_CLASS(klass);

  gobject_class->set_property = gst_retailcv_set_property;
  gobject_class->get_property = gst_retailcv_get_property;
  gobject_class->finalize = gst_retailcv_finalize;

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

  g_object_class_install_property(
      gobject_class, PROP_ONET,
      g_param_spec_boolean("onet", "ONet",
                           "Draw ONet's 5 landmarks on the objects from gie-id",
                           FALSE, PARAM_FLAGS));

  g_object_class_install_property(
      gobject_class, PROP_ONET_DIR,
      g_param_spec_string("onet-dir", "ONet folder",
                          "Folder with det3_relu.prototxt and .caffemodel",
                          "models/onet", PARAM_FLAGS));

  gst_element_class_set_static_metadata(
      element_class, "Retail CV", "Filter/Video",
      "Counts Deepstream objects per batch", "Fausto Gomez");

  gst_element_class_add_pad_template(element_class,
                                     gst_static_pad_template_get(&src_factory));
  gst_element_class_add_pad_template(
      element_class, gst_static_pad_template_get(&sink_factory));

  trans_class->start = GST_DEBUG_FUNCPTR(gst_retailcv_start);
  trans_class->stop = GST_DEBUG_FUNCPTR(gst_retailcv_stop);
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
  self->onet = FALSE;
  self->onet_dir = g_strdup("models/onet"); /* = the property's default */
  self->net = NULL;
}

/* the element writes pixels if any effect is on; otherwise buffers pass
 * through untouched */
static void update_passthrough(GstRetailCv *self) {
  gst_base_transform_set_passthrough(GST_BASE_TRANSFORM(self),
                                     !self->blur && !self->onet);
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
    update_passthrough(self);
    break;
  case PROP_ONET:
    self->onet = g_value_get_boolean(value);
    update_passthrough(self);
    break;
  case PROP_ONET_DIR:
    /* a string property: the struct owns its copy, so free the old one */
    g_free(self->onet_dir);
    self->onet_dir = g_value_dup_string(value);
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
  case PROP_BLUR:
    g_value_set_boolean(value, self->blur);
    break;
  case PROP_ONET:
    g_value_set_boolean(value, self->onet);
    break;
  case PROP_ONET_DIR:
    g_value_set_string(value, self->onet_dir); /* the GValue makes a copy */
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
    break;
  }
}

/* the object is being destroyed: free what it owns, then chain up */
static void gst_retailcv_finalize(GObject *object) {
  GstRetailCv *self = GST_RETAILCV(object);

  g_free(self->onet_dir);
  delete (cv::dnn::Net *)self->net; /* normally already freed by stop */

  G_OBJECT_CLASS(gst_retailcv_parent_class)->finalize(object);
}

static gboolean gst_retailcv_start(GstBaseTransform *trans) {
  GstRetailCv *self = GST_RETAILCV(trans);
  self->count = 0;
  self->onet_faces = 0;
  self->onet_us = 0;

  if (!self->onet)
    return TRUE;

  gchar *proto = g_build_filename(self->onet_dir, "det3_relu.prototxt", NULL);
  gchar *model = g_build_filename(self->onet_dir, "det3_relu.caffemodel", NULL);
  try {
    cv::dnn::Net net = cv::dnn::readNetFromCaffe(proto, model);
    if (!net.empty())
      self->net = new cv::dnn::Net(net);
  } catch (const cv::Exception &e) {
    GST_ERROR_OBJECT(self, "OpenCV: %s", e.what());
  }

  if (!self->net)
    GST_ELEMENT_ERROR(self, RESOURCE, NOT_FOUND,
                      ("could not load ONet from \"%s\"", self->onet_dir),
                      ("files: %s, %s", proto, model));
  g_free(proto);
  g_free(model);

  return self->net != NULL;
}

static gboolean gst_retailcv_stop(GstBaseTransform *trans) {
  GstRetailCv *self = GST_RETAILCV(trans);
  delete (cv::dnn::Net *)self->net;
  self->net = NULL;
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

/* ONet's input from a face in the RGBA frame: 48x48 RGB, transposed
 * (MATLAB-trained), (pixel - 127.5) * 0.0078125. Same as tools/onet_test.cpp
 * except RGBA -> RGB. G_GNUC_UNUSED until landmarks_frame calls it. */
G_GNUC_UNUSED static cv::Mat onet_blob(const cv::Mat &face_rgba) {
  cv::Mat rgb, small;
  cv::cvtColor(face_rgba, rgb, cv::COLOR_RGBA2RGB);
  cv::resize(rgb, small, cv::Size(48, 48));
  cv::transpose(small, small);
  return cv::dnn::blobFromImage(small, 0.0078125, cv::Size(),
                                cv::Scalar(127.5, 127.5, 127.5), false, false);
}

static void blur_object(GstRetailCv *self, cv::Mat &image,
                        NvDsFrameMeta *frame) {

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
}

static cv::Rect square_box(const NvOSD_RectParams *r, const cv::Rect &bounds) {
  int side = (int)MAX(r->width, r->height);
  int cx = (int)(r->left + r->width / 2);
  int cy = (int)(r->top + r->height / 2);
  return cv::Rect(cx - side / 2, cy - side / 2, side, side) & bounds;
}
static void draw_landmarks(GstRetailCv *self, cv::Mat &image,
                           NvDsFrameMeta *frame) {
  cv::dnn::Net *net = (cv::dnn::Net *)self->net;
  cv::Rect bounds(0, 0, image.cols, image.rows);
  static const std::vector<cv::String> names = {"prob1", "conv6-2", "conv6-3"};

  for (NvDsMetaList *l_obj = frame->obj_meta_list; l_obj != NULL;
       l_obj = l_obj->next) {
    NvDsObjectMeta *obj = (NvDsObjectMeta *)l_obj->data;
    if (obj->unique_component_id != (gint)self->gie_id)
      continue;

    cv::Rect box = square_box(&obj->rect_params, bounds);
    if (box.width < 12 || box.height < 12)
      continue;

    gint64 t0 = g_get_monotonic_time();
    net->setInput(onet_blob(image(box)));
    std::vector<cv::Mat> outs;
    net->forward(outs, names);
    self->onet_us += g_get_monotonic_time() - t0;
    self->onet_faces++;

    const float *prob = outs[0].ptr<float>();
    const float *marks = outs[2].ptr<float>();
    if (prob[1] < 0.5f) /* ONet does not think this is a face */
      continue;

    for (int i = 0; i < 5; i++) {
      cv::Point p(box.x + marks[i] * box.width,
                  box.y + marks[i + 5] * box.height);
      /* the image is RGBA, so the colour is (R, G, B, A): green */
      cv::circle(image, p, 3, cv::Scalar(0, 255, 0, 255), -1);
    }
  }
}
static void process_frame(GstRetailCv *self, NvBufSurface *surface,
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

  if (self->blur)
    blur_object(self, image, frame);
  if (self->onet && self->net)
    draw_landmarks(self, image, frame);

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
  if (self->blur || self->onet) {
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
      process_frame(self, surface, frame);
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

  if (!self->silent && self->count % 100 == 0) {
    g_print("retailcv: %" G_GUINT64_FORMAT " buffers\n", self->count);
    if (self->onet_faces > 0) {
      g_print("retailcv: ONet %.2f ms per face (%" G_GUINT64_FORMAT " faces)\n",
              self->onet_us / 1000.0 / self->onet_faces, self->onet_faces);
      self->onet_faces = 0;
      self->onet_us = 0;
    }
  }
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
