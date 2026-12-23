#ifndef __GST_RETAILCV_H__
#define __GST_RETAILCV_H__

#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>

G_BEGIN_DECLS

#define GST_TYPE_RETAILCV (gst_retailcv_get_type())
#define GST_RETAILCV(obj)                                                      \
  (G_TYPE_CHECK_INSTANCE_CAST((obj), GST_TYPE_RETAILCV, GstRetailCv))
#define GST_RETAILCV_CLASS(klass)                                              \
  (G_TYPE_CHECK_CLASS_CAST((klass), GST_TYPE_RETAILCV, GstRetailCvClass))
#define GST_IS_RETAILCV(obj)                                                   \
  (G_TYPE_CHECK_INSTANCE_TYPE((obj), GST_TYPE_RETAILCV))
#define GST_IS_RETAILCV_CLASS(klass)                                           \
  (G_TYPE_CHECK_CLASS_TYPE((klass), GST_TYPE_RETAILCV))

typedef struct _GstRetailCv { 
  GstBaseTransform parent;

  gboolean silent;
  gboolean blur;
  guint gie_id;
  guint64 count;

  /* ONet facial landmarks */
  gboolean onet;
  gchar *onet_dir;   /* folder with det3_relu.prototxt + .caffemodel */
  gpointer net;      /* cv::dnn::Net *, loaded in start, freed in stop; a
                        plain pointer because this header is C (no OpenCV) */
  guint64 onet_faces;
  gint64 onet_us;
} GstRetailCv;

typedef struct _GstRetailCvClass { 
  GstBaseTransformClass parent_class;
} GstRetailCvClass;

GType gst_retailcv_get_type(void);

G_END_DECLS 

#endif /* ifndef __GST_RETAILCV_H__                                            \
#define __GST_RETAILCV_H__(args) */
