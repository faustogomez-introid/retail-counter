#ifndef __GST_MY_FILTER_H
#define __GST_MY_FILTER_H

#include "gst/gstelement.h"
#include "gst/gstpad.h"
#include <gst/gst.h>

G_BEGIN_DECLS

/* Standard macros for defining types for this element. */
#define GST_TYPE_MY_FILTER (gst_my_filter_get_type())
#define GST_MY_FILTER(obj)                                                     \
  (G_TYPE_CHECK_INSTANCE_CAST((obj), GST_TYPE_MY_FILTER, GstMyFilter))
#define GST_MY_FILTER_CLASS(klass)                                             \
  (G_TYPE_CHECK_CLASS_CAST((klass), GST_TYPE_MY_FILTER, GstMyFilterClass))
#define GST_IS_MY_FILTER(obj)                                                  \
(G_TYPE_CHECK_INSTANCE_TYPE((obj), GST_TYPE_MY_FILTER)
#define GST_IS_MY_FILTER_CLASS(klass)                                          \
                                                                               \
  (G_TYPE_CHECK_CLASS_TYPE((klass), GST_TYPE_MY_FILTER))

/* Definition of structure storing data for this element. */
typedef struct _GstMyFilter {
  GstElement element;

  GstPad *sinkpad, *srcpad;

  gboolean silent;
  guint64 count;
} GstMyFilter;

/* Standard definition defining a calss for this element */
typedef struct _GstMyFilterClass {
  GstElementClass parent_class;
} GstMyFilterClass;

/* Standard function returning type information */
GType gst_my_filter_get_type(void);

G_END_DECLS

#endif
