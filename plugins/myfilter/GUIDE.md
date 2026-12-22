# Writing a GStreamer element: `myfilter`

A hand-typed version of the GStreamer Plugin Writer's Guide example
("Constructing the Boilerplate" + "The chain function"), adapted to this
Jetson. You type `gstmyfilter.h` and `gstmyfilter.c` in this folder, one
section at a time; each section says what the code is for.

What you end with: an element called `myfilter` that passes every buffer
through unchanged, counts them, prints every 100th, and has one property,
`silent`, to turn the printing off.

```
videotestsrc ─► myfilter ─► fakesink
                  │
                  └─ "myfilter: 100 buffers", "myfilter: 200 buffers", ...
```

## Differences from the online guide

| guide | here | why |
|---|---|---|
| `GST_ELEMENT_REGISTER_DECLARE/DEFINE`, `GST_ELEMENT_REGISTER(...)` | `gst_element_register(...)` in `plugin_init` | those macros are GStreamer 1.20+; the Jetson has **1.16.3** |
| gst-template + `make_element` + meson | one `gcc` command | one file needs no build system (the guide itself says that part is outdated) |
| `PACKAGE`, `VERSION` from the build system | two `#define`s at the top of the `.c` | no build system to define them |
| audio caps example | `ANY` | we pass anything through untouched; later video and NVMM buffers too |

## The pieces, before typing

An element is a **GObject class** written in C. C has no classes, so
GObject uses two structs and a few macros:

- the **instance struct** (`GstMyFilter`): one per element you create;
  your fields live here (pads, properties, counters);
- the **class struct** (`GstMyFilterClass`): one per type; it holds the
  function pointers (virtual methods);
- **inheritance** = putting the parent struct **first**. A
  `GstMyFilter *` is then also a valid `GstElement *`, which is how
  GStreamer can treat your element like any other.

The functions you write, and who calls them:

| function | called | job |
|---|---|---|
| `class_init` | once, when the type is first used | register properties, metadata, pad templates |
| `init` | each time an element is created | create the pads, set defaults |
| `set_property` / `get_property` | `g_object_set` / `g_object_get`, `gst-inspect` | copy values in/out of the struct |
| `sink_event` | each event on the sink pad (caps, segment, EOS…) | react, then forward |
| `chain` | **each buffer** on the sink pad | the actual work, then push it on |
| `plugin_init` | when the `.so` is loaded | register the element under a name |

---

## Part 1 — the header: `gstmyfilter.h`

```bash
cd ~/code/retail-counter/plugins/myfilter
nvim gstmyfilter.h
```

### 1.1 Include guard and GStreamer

The guard stops the header being included twice. `G_BEGIN_DECLS` /
`G_END_DECLS` make it usable from C++ too (they become `extern "C"`).

```c
#ifndef __GST_MY_FILTER_H__
#define __GST_MY_FILTER_H__

#include <gst/gst.h>

G_BEGIN_DECLS
```

### 1.2 Type macros

Every GObject type has these. `GST_TYPE_MY_FILTER` gives the type's ID
(registered at runtime); the others are **checked casts**:
`GST_MY_FILTER(obj)` is like `(GstMyFilter *)obj`, but GObject verifies
the object really is a `GstMyFilter` (in debug builds) and warns if not.
You will use `GST_MY_FILTER(...)` in almost every function.

```c
/* Standard macros for defining types for this element. */
#define GST_TYPE_MY_FILTER (gst_my_filter_get_type())
#define GST_MY_FILTER(obj) \
  (G_TYPE_CHECK_INSTANCE_CAST((obj), GST_TYPE_MY_FILTER, GstMyFilter))
#define GST_MY_FILTER_CLASS(klass) \
  (G_TYPE_CHECK_CLASS_CAST((klass), GST_TYPE_MY_FILTER, GstMyFilterClass))
#define GST_IS_MY_FILTER(obj) \
  (G_TYPE_CHECK_INSTANCE_TYPE((obj), GST_TYPE_MY_FILTER))
#define GST_IS_MY_FILTER_CLASS(klass) \
  (G_TYPE_CHECK_CLASS_TYPE((klass), GST_TYPE_MY_FILTER))
```

### 1.3 The instance struct

`GstElement element` **first**: that is the inheritance. Then the two
pads (this element makes its own; base classes later will do it for
you), the property value, and our counter.

```c
/* Definition of structure storing data for this element. */
typedef struct _GstMyFilter {
  GstElement element;

  GstPad *sinkpad, *srcpad;

  gboolean silent;
  guint64 count;
} GstMyFilter;
```

### 1.4 The class struct

Only the parent class for now: we add no virtual methods of our own.

```c
/* Standard definition defining a class for this element. */
typedef struct _GstMyFilterClass {
  GstElementClass parent_class;
} GstMyFilterClass;
```

### 1.5 The type function, and close the guard

`gst_my_filter_get_type()` is declared here and *generated* in the `.c`
by `G_DEFINE_TYPE`. The guide's `GST_ELEMENT_REGISTER_DECLARE` line is
left out (1.20+ only).

```c
/* Standard function returning type information. */
GType gst_my_filter_get_type(void);

G_END_DECLS

#endif /* __GST_MY_FILTER_H__ */
```

---

## Part 2 — the element: `gstmyfilter.c`

```bash
nvim gstmyfilter.c
```

### 2.1 Build-system defines and the header

`GST_PLUGIN_DEFINE` (at the end) uses `PACKAGE` and `VERSION`. A meson
or autotools build would define them; we have just `gcc`, so define them
here, **before** any include.

```c
/* normally defined by the build system; GST_PLUGIN_DEFINE needs them */
#define PACKAGE "myfilter"
#define VERSION "1.0"

#include "gstmyfilter.h"
```

### 2.2 Property IDs

Each property gets a number. `0` is reserved by GObject, hence `PROP_0`.

```c
/* property ids: PROP_0 is reserved by GObject */
enum { PROP_0, PROP_SILENT };
```

### 2.3 Pad templates

A template describes a pad the element has: name, direction, when it
exists (`ALWAYS` = from creation), and which formats (**caps**) it
accepts. `ANY` accepts everything. These are what `gst-inspect` prints
under "Pad Templates", and what GStreamer checks when you link elements.

```c
/* pad templates: one sink, one src, always present, any format */
static GstStaticPadTemplate sink_factory =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS,
                            GST_STATIC_CAPS("ANY"));

static GstStaticPadTemplate src_factory =
    GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS,
                            GST_STATIC_CAPS("ANY"));
```

### 2.4 `G_DEFINE_TYPE`: the one line that makes it a class

This macro generates `gst_my_filter_get_type()`, a static `parent_class`
pointer, and wires up your `class_init` and `init` by **naming
convention**: it expects functions called exactly
`gst_my_filter_class_init` and `gst_my_filter_init`. The third argument
is the parent type: here plain `GstElement`.

```c
/* generates gst_my_filter_get_type() and the parent_class pointer;
   "inherits" from GstElement */
G_DEFINE_TYPE(GstMyFilter, gst_my_filter, GST_TYPE_ELEMENT);
```

### 2.5 Forward declarations

`class_init` and `init` refer to these before they are defined below.

```c
static void gst_my_filter_set_property(GObject *object, guint prop_id,
                                       const GValue *value, GParamSpec *pspec);
static void gst_my_filter_get_property(GObject *object, guint prop_id,
                                       GValue *value, GParamSpec *pspec);
static gboolean gst_my_filter_sink_event(GstPad *pad, GstObject *parent,
                                         GstEvent *event);
static GstFlowReturn gst_my_filter_chain(GstPad *pad, GstObject *parent,
                                         GstBuffer *buf);
```

### 2.6 `class_init`: once per type

Three jobs:

1. **Plug in the property functions.** `klass` is our class struct, but
   because of the "parent first" rule it is also a `GObjectClass` and a
   `GstElementClass`; the casts give you those views. Setting
   `gobject_class->set_property` is overriding a virtual method.
2. **Declare the property**: name (`silent`, what you write in
   `g_object_set` and `gst-launch`), nick, description, default
   (`FALSE`), flags (readable + writable).
3. **Metadata and pad templates**: what `gst-inspect` shows, and the pads
   the element can have.

```c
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
      "Passes buffers through and counts them", "Fausto Gomez");

  gst_element_class_add_pad_template(
      element_class, gst_static_pad_template_get(&src_factory));
  gst_element_class_add_pad_template(
      element_class, gst_static_pad_template_get(&sink_factory));
}
```

### 2.7 `init`: once per element

Create the two pads from the templates and add them to the element. On
the **sink** pad (where data comes in) install two callbacks: one for
events, one for buffers (the *chain* function).

`GST_PAD_SET_PROXY_CAPS`: when a neighbour asks "what formats can you
take?", the pad forwards the question to the element on the other side
instead of answering `ANY`. Right for a pass-through: we accept exactly
what downstream accepts. Without it, linking between NVIDIA elements
later can fail to negotiate.

`GST_DEBUG_FUNCPTR` only gives the function a readable name in debug
logs; it does not change behaviour.

```c
/* once per element created: make the pads, set defaults */
static void gst_my_filter_init(GstMyFilter *filter) {
  filter->sinkpad = gst_pad_new_from_static_template(&sink_factory, "sink");
  gst_pad_set_event_function(filter->sinkpad,
                             GST_DEBUG_FUNCPTR(gst_my_filter_sink_event));
  gst_pad_set_chain_function(filter->sinkpad,
                             GST_DEBUG_FUNCPTR(gst_my_filter_chain));
  /* we don't change the format: answer caps questions with the peer's */
  GST_PAD_SET_PROXY_CAPS(filter->sinkpad);
  gst_element_add_pad(GST_ELEMENT(filter), filter->sinkpad);

  filter->srcpad = gst_pad_new_from_static_template(&src_factory, "src");
  GST_PAD_SET_PROXY_CAPS(filter->srcpad);
  gst_element_add_pad(GST_ELEMENT(filter), filter->srcpad);

  filter->silent = FALSE;
  filter->count = 0;
}
```

### 2.8 Properties: `set_property` and `get_property`

GObject calls these with the property ID from 2.2. A `GValue` is a box
that can hold any type; `g_value_get_boolean` / `g_value_set_boolean`
take the value out / put it in. The `default` case warns about an ID we
never registered (a bug).

This pattern (enum id, `install_property`, one `case` in each function)
is repeated for every property an element has. That is why `dsexample`
looks long.

```c
/* g_object_set(element, "silent", TRUE, NULL) ends up here */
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

/* g_object_get and gst-inspect end up here */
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
```

### 2.9 Events

Besides buffers, a stream carries **events**: CAPS (the format),
SEGMENT, EOS, flushes… They arrive on the sink pad. We only peek at EOS
to print the total; then `gst_pad_event_default` does the normal thing,
which for a simple filter is "forward it to the src pad". **Always
forward**: an element that swallows EOS stops the pipeline from ever
finishing (remember the slow Ctrl+C in your app: that is EOS taking time
to travel through every element).

`parent` is the element that owns the pad, i.e. our filter.

```c
/* events arriving on the sink pad (caps, segment, EOS, ...) */
static gboolean gst_my_filter_sink_event(GstPad *pad, GstObject *parent,
                                         GstEvent *event) {
  GstMyFilter *filter = GST_MY_FILTER(parent);

  if (GST_EVENT_TYPE(event) == GST_EVENT_EOS && !filter->silent)
    g_print("myfilter: EOS after %" G_GUINT64_FORMAT " buffers\n",
            filter->count);

  /* default handling forwards the event downstream */
  return gst_pad_event_default(pad, parent, event);
}
```

### 2.10 The chain function: the actual work

Called for **every buffer** that reaches the sink pad: this is the slot
your probe code would go in. Ownership rule: you **receive** a reference
to `buf`, and `gst_pad_push` **passes it on** to the next element. So
after pushing, don't touch `buf`; and if you decided to drop a buffer
instead, you would have to `gst_buffer_unref(buf)` yourself.

The return value is how flow problems travel back upstream:
`GST_FLOW_OK`, `GST_FLOW_EOS`, `GST_FLOW_ERROR`… We just return whatever
the next element answered.

```c
/* every buffer: count it, push it on unchanged */
static GstFlowReturn gst_my_filter_chain(GstPad *pad, GstObject *parent,
                                         GstBuffer *buf) {
  GstMyFilter *filter = GST_MY_FILTER(parent);

  filter->count++;
  if (!filter->silent && filter->count % 100 == 0)
    g_print("myfilter: %" G_GUINT64_FORMAT " buffers\n", filter->count);

  /* we own buf; gst_pad_push hands ownership downstream */
  return gst_pad_push(filter->srcpad, buf);
}
```

### 2.11 Registration: `plugin_init` and `GST_PLUGIN_DEFINE`

`plugin_init` runs when GStreamer loads the `.so`, and registers our
type under the name `myfilter`: the string you will give to
`gst_element_factory_make` and `gst-launch`. `GST_RANK_NONE` = never
chosen automatically by `decodebin` and friends.

`GST_PLUGIN_DEFINE` exports the plugin's description. Its third argument,
`myfilter`, is the **plugin** name and must match the file name:
`libgst` + `myfilter` + `.so`. GStreamer caches all this in its registry,
which is why it must not depend on runtime conditions.

```c
/* called when the .so is loaded: register the element by name */
static gboolean plugin_init(GstPlugin *plugin) {
  return gst_element_register(plugin, "myfilter", GST_RANK_NONE,
                              GST_TYPE_MY_FILTER);
}

/* plugin name "myfilter" must match the file name libgstmyfilter.so */
GST_PLUGIN_DEFINE(GST_VERSION_MAJOR, GST_VERSION_MINOR, myfilter,
                  "My filter plugin", plugin_init, VERSION, "LGPL", PACKAGE,
                  "https://gstreamer.freedesktop.org/")
```

---

## Part 3 — build and test

### 3.1 Compile into a plugin

`-shared -fPIC`: build a shared library (`.so`), not a program.
`pkg-config` adds the GStreamer include paths and libraries. `-Wall`
shows warnings: aim for none.

```bash
cd ~/code/retail-counter/plugins/myfilter
gcc -Wall -shared -fPIC -o libgstmyfilter.so gstmyfilter.c \
    $(pkg-config --cflags --libs gstreamer-1.0)
```

### 3.2 Is it found?

`GST_PLUGIN_PATH=.` tells GStreamer to also scan this folder (no
`make install`, no sudo).

```bash
GST_PLUGIN_PATH=. gst-inspect-1.0 myfilter
```

Check that you see your metadata (`Long-name  My filter`), the two pad
templates (`SINK` and `SRC`, `ANY`), and the property `silent`.

If it says "No such element or plugin": the `.so` name doesn't match the
plugin name in `GST_PLUGIN_DEFINE`, or the build failed. Run
`GST_PLUGIN_PATH=. gst-inspect-1.0 ./libgstmyfilter.so` to see the
loading error.

### 3.3 Run it

```bash
GST_PLUGIN_PATH=. gst-launch-1.0 -q videotestsrc num-buffers=300 ! myfilter ! fakesink
```

Expected:

```
myfilter: 100 buffers
myfilter: 200 buffers
myfilter: 300 buffers
myfilter: EOS after 300 buffers
```

And with the property (should print nothing):

```bash
GST_PLUGIN_PATH=. gst-launch-1.0 -q videotestsrc num-buffers=300 ! myfilter silent=true ! fakesink
```

**Done with Part 3 when** both runs behave as above and `gcc -Wall`
printed no warnings.

---

## Next (to be written when you get there)

- **Part 4 — the same element on `GstBaseTransform`.** Change the parent
  to `GstBaseTransform`, delete both pads, the chain function and the
  event function, and implement only `transform_ip`. Same output, much
  less code: this is the structure of `dsexample` and `nvinfer`.
- **Part 5 — DeepStream-aware.** In `transform_ip`, read the batch meta
  and walk frames and objects like your probe; print faces per frame.
  Put it in the app after `sgie_landmarks`.
- **Part 6 — pixels.** `NvBufSurface`, `NvBufSurfTransform` to an RGBA
  CPU buffer, `cv::Mat`: what `dsexample` does with its crops.
