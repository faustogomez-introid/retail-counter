# Part 4 — the same element on `GstBaseTransform`: `retailcv`

`myfilter` (in `../myfilter/`) built everything by hand: two pads, a
chain function that pushes each buffer on, an event function, proxy caps.
Here you write the **same behaviour** (count buffers, print every 100th,
`silent` property, total at EOS) on top of `GstBaseTransform`, the base
class that `nvinfer`, `nvdsosd` and `dsexample` use. This element is the
one that grows in Parts 5 and 6 (DeepStream metadata, then pixels) and
ends up in the app.

Type `gstretailcv.h` and `gstretailcv.c` in this folder. Keep
`../myfilter/gstmyfilter.c` open next to it: most sections say what
changed compared to it.

## What the base class does for you

| in `myfilter` you wrote | with `GstBaseTransform` |
|---|---|
| two `GstPad *` fields, created and added in `init` | the base class creates the `sink` and `src` pads from your templates |
| `GST_PAD_SET_PROXY_CAPS` | caps negotiation is handled (same caps in and out by default) |
| chain function + `gst_pad_push` | you write `transform_ip`; the base class receives the buffer, calls you, and pushes it |
| event function + `gst_pad_event_default` | optional: override `sink_event` only if you want to see events, then hand them to the parent |
| nothing (you never thought about it) | buffer writability, allocation queries, QoS, flushing |

The line count barely drops in a toy like this (properties and
registration are the same), but the parts that disappear are the ones
that are easy to get wrong in real elements.

The virtual methods you fill in, on `GstBaseTransformClass`:

| method | called | here |
|---|---|---|
| `start` | READY → PAUSED: before data flows | reset the counter (later: allocate buffers, load a model) |
| `stop` | PAUSED → READY | not needed yet (later: free them) |
| `sink_event` | each event on the sink pad | print the total at EOS, then chain up to the parent |
| `transform_ip` | **each buffer** | count; return `GST_FLOW_OK` |

---

## Part 1 — the header: `gstretailcv.h`

```bash
cd ~/code/retail-counter/plugins/retailcv
nvim gstretailcv.h
```

### 1.1 Guard and includes

New include: the base class lives in a separate library,
**gstreamer-base**, with its own header.

```c
#ifndef __GST_RETAILCV_H__
#define __GST_RETAILCV_H__

#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>

G_BEGIN_DECLS
```

### 1.2 Type macros

Same five macros as `myfilter`, renamed. The naming convention matters
here: type `GstRetailCv`, function prefix `gst_retailcv_`, macro
prefix `GST_RETAILCV` / `GST_TYPE_RETAILCV`. Watch the parentheses on the
first cast (the bug you had in `myfilter`).

```c
#define GST_TYPE_RETAILCV (gst_retailcv_get_type())
#define GST_RETAILCV(obj) \
  (G_TYPE_CHECK_INSTANCE_CAST((obj), GST_TYPE_RETAILCV, GstRetailCv))
#define GST_RETAILCV_CLASS(klass) \
  (G_TYPE_CHECK_CLASS_CAST((klass), GST_TYPE_RETAILCV, GstRetailCvClass))
#define GST_IS_RETAILCV(obj) \
  (G_TYPE_CHECK_INSTANCE_TYPE((obj), GST_TYPE_RETAILCV))
#define GST_IS_RETAILCV_CLASS(klass) \
  (G_TYPE_CHECK_CLASS_TYPE((klass), GST_TYPE_RETAILCV))
```

### 1.3 Instance and class structs

**Changed:** the first field is now `GstBaseTransform` (one level below
`GstElement` in the chain), and the two `GstPad *` fields are **gone**.
Same for the class struct.

```
GObject → GstObject → GstElement → GstBaseTransform → GstRetailCv
```

```c
typedef struct _GstRetailCv {
  GstBaseTransform parent;

  gboolean silent;
  guint64 count;
} GstRetailCv;

typedef struct _GstRetailCvClass {
  GstBaseTransformClass parent_class;
} GstRetailCvClass;
```

### 1.4 Type function and close

```c
GType gst_retailcv_get_type(void);

G_END_DECLS

#endif /* __GST_RETAILCV_H__ */
```

---

## Part 2 — the element: `gstretailcv.c`

```bash
nvim gstretailcv.c
```

### 2.1 Defines, include, property IDs, pad templates

Identical to `myfilter` apart from the names. The templates **must** be
called `"sink"` and `"src"`: that is how the base class finds them to
create its pads.

```c
#define PACKAGE "retailcv"
#define VERSION "1.0"

#include "gstretailcv.h"

enum { PROP_0, PROP_SILENT };

static GstStaticPadTemplate sink_factory =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS,
                            GST_STATIC_CAPS("ANY"));

static GstStaticPadTemplate src_factory =
    GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS,
                            GST_STATIC_CAPS("ANY"));
```

### 2.2 `G_DEFINE_TYPE` with the new parent

**Changed:** the third argument is `GST_TYPE_BASE_TRANSFORM`. This is
the whole "inherit from the base class" step. The macro also creates a
variable `gst_retailcv_parent_class`, a pointer to the parent's class
struct: you need it in 2.7 to call the parent's version of a method.

```c
G_DEFINE_TYPE(GstRetailCv, gst_retailcv, GST_TYPE_BASE_TRANSFORM);
```

### 2.3 Forward declarations

**Changed:** no chain function and no pad event function. Instead, base
class methods: their arguments are `GstBaseTransform *trans` (the element
itself) instead of a pad plus its parent.

```c
static void gst_retailcv_set_property(GObject *object, guint prop_id,
                                      const GValue *value, GParamSpec *pspec);
static void gst_retailcv_get_property(GObject *object, guint prop_id,
                                      GValue *value, GParamSpec *pspec);
static gboolean gst_retailcv_start(GstBaseTransform *trans);
static gboolean gst_retailcv_sink_event(GstBaseTransform *trans,
                                        GstEvent *event);
static GstFlowReturn gst_retailcv_transform_ip(GstBaseTransform *trans,
                                               GstBuffer *buf);
```

### 2.4 `class_init`

Same first half as `myfilter` (properties, metadata, templates).
**New:** a third view of the same class struct, `GstBaseTransformClass`,
and three of its virtual methods pointed at your functions. This is
overriding: the base class calls `trans_class->transform_ip` for every
buffer, and now that pointer leads to your code.

```c
static void gst_retailcv_class_init(GstRetailCvClass *klass) {
  GObjectClass *gobject_class = G_OBJECT_CLASS(klass);
  GstElementClass *element_class = GST_ELEMENT_CLASS(klass);
  GstBaseTransformClass *trans_class = GST_BASE_TRANSFORM_CLASS(klass);

  gobject_class->set_property = gst_retailcv_set_property;
  gobject_class->get_property = gst_retailcv_get_property;

  g_object_class_install_property(
      gobject_class, PROP_SILENT,
      g_param_spec_boolean("silent", "Silent", "Don't print buffer counts",
                           FALSE, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

  gst_element_class_set_static_metadata(
      element_class, "Retail CV", "Filter/Video",
      "Counts buffers (GstBaseTransform version)", "Fausto Gomez");

  gst_element_class_add_pad_template(
      element_class, gst_static_pad_template_get(&src_factory));
  gst_element_class_add_pad_template(
      element_class, gst_static_pad_template_get(&sink_factory));

  trans_class->start = GST_DEBUG_FUNCPTR(gst_retailcv_start);
  trans_class->sink_event = GST_DEBUG_FUNCPTR(gst_retailcv_sink_event);
  trans_class->transform_ip = GST_DEBUG_FUNCPTR(gst_retailcv_transform_ip);
}
```

### 2.5 `init`: no pads any more

**Changed:** nothing to create. Two switches tell the base class how this
element behaves:

- `set_in_place(TRUE)`: the output buffer **is** the input buffer; we
  never allocate a new one (that is what `transform_ip`, "in place",
  means; the other mode, `transform`, writes into a separate output
  buffer).
- `set_passthrough(TRUE)`: we don't modify the data, so the base class
  can skip making the buffer writable (no copy). `transform_ip` is still
  called. `dsexample` sets both, for the same reasons: it only adds
  metadata.

```c
static void gst_retailcv_init(GstRetailCv *self) {
  GstBaseTransform *trans = GST_BASE_TRANSFORM(self);

  gst_base_transform_set_in_place(trans, TRUE);
  gst_base_transform_set_passthrough(trans, TRUE);

  self->silent = FALSE;
  self->count = 0;
}
```

### 2.6 Properties

Identical to `myfilter` (renamed). `value` ↔ `self->silent`.

```c
static void gst_retailcv_set_property(GObject *object, guint prop_id,
                                      const GValue *value, GParamSpec *pspec) {
  GstRetailCv *self = GST_RETAILCV(object);

  switch (prop_id) {
  case PROP_SILENT:
    self->silent = g_value_get_boolean(value);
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
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
    break;
  }
}
```

### 2.7 `start` and `sink_event`

**New: `start`.** Called when the pipeline is about to run. Resetting
the counter here (and not only in `init`) means a pipeline that is
stopped and started again counts from zero. In Part 6 this is where the
CPU buffer for the crops gets allocated, like `dsexample`'s `start`.
Returning `FALSE` would refuse to start (with an error).

**Changed: `sink_event`.** Same EOS print as `myfilter`, but instead of
`gst_pad_event_default` you **chain up**: call the parent class's
`sink_event`, through `gst_retailcv_parent_class` from 2.2. You
overrode the method, so the base class's own event handling only happens
if you pass the event on. Forget this line and EOS (and caps, segments…)
never get handled.

```c
static gboolean gst_retailcv_start(GstBaseTransform *trans) {
  GstRetailCv *self = GST_RETAILCV(trans);
  self->count = 0;
  return TRUE;
}

static gboolean gst_retailcv_sink_event(GstBaseTransform *trans,
                                        GstEvent *event) {
  GstRetailCv *self = GST_RETAILCV(trans);

  if (GST_EVENT_TYPE(event) == GST_EVENT_EOS && !self->silent)
    g_print("retailcv: EOS after %" G_GUINT64_FORMAT " buffers\n",
            self->count);

  return GST_BASE_TRANSFORM_CLASS(gst_retailcv_parent_class)
      ->sink_event(trans, event);
}
```

### 2.8 `transform_ip`: the whole data path

**Changed:** compare with `myfilter`'s chain function. No
`gst_pad_push`, no ownership juggling: the base class owns the buffer,
lends it to you, and pushes it after you return `GST_FLOW_OK`. This
function is where your probe code will move in Part 5.

```c
static GstFlowReturn gst_retailcv_transform_ip(GstBaseTransform *trans,
                                               GstBuffer *buf) {
  GstRetailCv *self = GST_RETAILCV(trans);

  self->count++;
  if (!self->silent && self->count % 100 == 0)
    g_print("retailcv: %" G_GUINT64_FORMAT " buffers\n", self->count);

  return GST_FLOW_OK;
}
```

`buf` is unused for now; you will read its DeepStream metadata in Part 5.

### 2.9 Registration

Same as `myfilter`, renamed. The plugin name `retailcv` must match the
file name `libgstretailcv.so`.

```c
static gboolean plugin_init(GstPlugin *plugin) {
  return gst_element_register(plugin, "retailcv", GST_RANK_NONE,
                              GST_TYPE_RETAILCV);
}

GST_PLUGIN_DEFINE(GST_VERSION_MAJOR, GST_VERSION_MINOR, retailcv,
                  "Retail counter CV plugin", plugin_init, VERSION, "LGPL",
                  PACKAGE, "https://gstreamer.freedesktop.org/")
```

---

## Part 3 — build and test

### 3.1 Compile

**Changed:** link `gstreamer-base-1.0` too (that is where
`GstBaseTransform` lives). Without it: "undefined symbol
gst_base_transform_get_type" when GStreamer loads the plugin.

```bash
cd ~/code/retail-counter/plugins/retailcv
gcc -Wall -shared -fPIC -o libgstretailcv.so gstretailcv.c \
    $(pkg-config --cflags --libs gstreamer-1.0 gstreamer-base-1.0)
```

### 3.2 Inspect

```bash
GST_PLUGIN_PATH=. gst-inspect-1.0 retailcv
```

Look at the **Object Hierarchy** section: you should see
`GstBaseTransform` between `GstElement` and `GstRetailCv`, the chain from
1.3. Pads are listed even though you never created them: the base class
did, from your templates.

### 3.3 Run

```bash
GST_PLUGIN_PATH=. gst-launch-1.0 -q videotestsrc num-buffers=300 ! retailcv ! fakesink
GST_PLUGIN_PATH=. gst-launch-1.0 -q videotestsrc num-buffers=300 ! retailcv silent=true ! fakesink
```

Expected: the same four lines as `myfilter` (with `retailcv:`), and
nothing for the silent run.

**Done with Part 4 when** both runs match `myfilter`, `gcc -Wall` is
clean, and you can point at the three things that replaced the pads,
the chain function and the event function (the templates, `transform_ip`,
chaining up in `sink_event`).

---

# Part 5 — DeepStream-aware: read the batch metadata

The element now does what your probe does: get the `NvDsBatchMeta` of
each buffer and walk frames and objects. It counts the objects made by
one `nvinfer` (a new property, `gie-id`, default 2 = the face detector)
and prints a summary every 100 batches. Then it goes into the app's
pipeline after `sgie_landmarks`.

What is new in this part:

| change | why |
|---|---|
| caps `video/x-raw(memory:NVMM)` instead of `ANY` | it only makes sense on DeepStream batches; GStreamer now refuses to link it anywhere else |
| `#include <gstnvdsmeta.h>`, link `nvds_meta` + `nvdsgst_meta` | the batch meta API lives in DeepStream's libraries |
| a second property, `gie-id` (`guint`) | practice: one more enum id, `install_property`, two `case`s |
| a `Makefile` | the build command is getting long |

You edit your existing `gstretailcv.h` / `gstretailcv.c`; each section
says where.

## 5.1 Header: the new field

In the instance struct, add `gie_id` after `silent`:

```c
typedef struct _GstRetailCv {
  GstBaseTransform parent;

  gboolean silent;
  guint gie_id;
  guint64 count;
} GstRetailCv;
```

## 5.2 Include the DeepStream metadata API

In `gstretailcv.c`, after `#include "gstretailcv.h"`. `gstnvdsmeta.h`
declares `gst_buffer_get_nvds_batch_meta()` and includes `nvdsmeta.h`
(the structs you already know: `NvDsBatchMeta`, `NvDsFrameMeta`,
`NvDsObjectMeta`). The `<...>` form works because the Makefile adds
DeepStream's include folder to the search path.

```c
#include "gstretailcv.h"

#include <gstnvdsmeta.h>
```

## 5.3 Property id and NVMM caps

Add `PROP_GIE_ID` to the enum, and a caps string. Then **replace** both
`GST_STATIC_CAPS("ANY")` in the two templates with
`GST_STATIC_CAPS(RETAILCV_CAPS)`.

`memory:NVMM` is a *caps feature*: the buffers live in NVIDIA's GPU
memory, not in normal RAM. `{ NV12, RGBA }` is a list (from the guide:
braces = list): the two formats `nvstreammux` and `nvvideoconvert` give.
These are the same caps `dsexample` declares.

```c
enum { PROP_0, PROP_SILENT, PROP_GIE_ID };

/* DeepStream batches in GPU memory, as nvinfer and dsexample accept */
#define RETAILCV_CAPS "video/x-raw(memory:NVMM), format=(string){ NV12, RGBA }"

static GstStaticPadTemplate sink_factory =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS,
                            GST_STATIC_CAPS(RETAILCV_CAPS));

static GstStaticPadTemplate src_factory =
    GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS,
                            GST_STATIC_CAPS(RETAILCV_CAPS));
```

## 5.4 Register the property (`class_init`)

After the `silent` property. A `uint` property has a range (min, max)
and a default; `gst-inspect` shows all three, and `gst-launch`
rejects values outside the range.

```c
  g_object_class_install_property(
      gobject_class, PROP_GIE_ID,
      g_param_spec_uint("gie-id", "GIE id",
                        "Count objects made by the nvinfer with this "
                        "gie-unique-id",
                        0, G_MAXUINT, 2,
                        G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
```

Optional: change the description in `set_static_metadata` to something
like "Counts DeepStream objects per batch".

## 5.5 Default (`init`) and the two `case`s

In `init`, with the other defaults:

```c
  self->gie_id = 2;
```

In `set_property`, a new case (box → field):

```c
  case PROP_GIE_ID:
    self->gie_id = g_value_get_uint(value);
    break;
```

In `get_property` (field → box):

```c
  case PROP_GIE_ID:
    g_value_set_uint(value, self->gie_id);
    break;
```

## 5.6 `transform_ip`: your probe, inside the element

Replace the body. Compare it with `pgie_src_pad_buffer_probe` in
`src/main.c`: same batch meta, same two loops. Differences:

- you get the buffer directly as `buf` (a probe digs it out of
  `info->data`);
- you return `GST_FLOW_OK` (a probe returns `GST_PAD_PROBE_OK`);
- the setting comes from a property (`self->gie_id`) instead of a
  hard-coded `2`.

`GST_WARNING_OBJECT` is GStreamer's logging: silent by default, shown
with `GST_DEBUG=retailcv:3` or higher. With NVMM caps every buffer
should carry batch meta, but checking costs nothing and avoids a crash
if the element is ever placed before `nvstreammux`.

`unique_component_id` is a `gint` and `gie_id` a `guint`, hence the
cast in the comparison (otherwise `-Wall` warns about comparing signed
and unsigned).

```c
static GstFlowReturn gst_retailcv_transform_ip(GstBaseTransform *trans,
                                               GstBuffer *buf) {
  GstRetailCv *self = GST_RETAILCV(trans);

  NvDsBatchMeta *batch_meta = gst_buffer_get_nvds_batch_meta(buf);
  if (!batch_meta) {
    GST_WARNING_OBJECT(self, "buffer without NvDsBatchMeta, skipped");
    return GST_FLOW_OK;
  }

  guint objects = 0;
  for (NvDsMetaList *l_frame = batch_meta->frame_meta_list; l_frame != NULL;
       l_frame = l_frame->next) {
    NvDsFrameMeta *frame = (NvDsFrameMeta *)l_frame->data;
    for (NvDsMetaList *l_obj = frame->obj_meta_list; l_obj != NULL;
         l_obj = l_obj->next) {
      NvDsObjectMeta *obj = (NvDsObjectMeta *)l_obj->data;
      if (obj->unique_component_id == (gint)self->gie_id)
        objects++;
    }
  }

  self->count++;
  if (!self->silent && self->count % 100 == 0)
    g_print("retailcv: batch %" G_GUINT64_FORMAT ": %u frames, %u objects "
            "from gie %u\n",
            self->count, batch_meta->num_frames_in_batch, objects,
            self->gie_id);

  return GST_FLOW_OK;
}
```

In `sink_event`, change the EOS message from "buffers" to "batches":
in DeepStream one buffer = one batch of frames.

## 5.7 The Makefile

Create `Makefile` in this folder. **The indented lines under a target
must start with a real Tab**, not spaces (`make` fails with "missing
separator" otherwise; in nvim, `:set noexpandtab` before typing them).

- `-I$(DS)/sources/includes`: where `gstnvdsmeta.h` and `nvdsmeta.h`
  are;
- `-lnvdsgst_meta -lnvds_meta`: the libraries with
  `gst_buffer_get_nvds_batch_meta` and the meta functions;
- `-Wl,-rpath,$(DS)/lib`: records that folder inside the `.so`, so it
  finds those libraries when GStreamer loads it (they are not in the
  system library path).

```make
DS ?= /opt/nvidia/deepstream/deepstream
PKGS := gstreamer-1.0 gstreamer-base-1.0

CFLAGS := -Wall -fPIC -I$(DS)/sources/includes $(shell pkg-config --cflags $(PKGS))
LIBS := -shared $(shell pkg-config --libs $(PKGS)) \
        -L$(DS)/lib -lnvdsgst_meta -lnvds_meta -Wl,-rpath,$(DS)/lib

TARGET := libgstretailcv.so

all: $(TARGET)

$(TARGET): gstretailcv.c gstretailcv.h Makefile
	$(CC) $(CFLAGS) -o $@ gstretailcv.c $(LIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
```

Build: `make`. From now on `make` replaces the long `gcc` command.

## 5.8 Test outside the app

**Inspect:** the pad templates now show `video/x-raw(memory:NVMM)`, and
there is a `gie-id` property with its range and default.

```bash
GST_PLUGIN_PATH=. gst-inspect-1.0 retailcv
```

**The old test now fails, on purpose:**

```bash
GST_PLUGIN_PATH=. gst-launch-1.0 -q videotestsrc num-buffers=10 ! retailcv ! fakesink
```

Expected: `could not link videotestsrc0 to retailcv0`. `videotestsrc`
makes frames in normal memory; your caps only accept NVMM. That is caps
negotiation doing its job.

**A minimal DeepStream pipeline** (test frames → GPU memory → muxer →
your element):

```bash
GST_PLUGIN_PATH=. gst-launch-1.0 -q \
  videotestsrc num-buffers=300 ! nvvideoconvert ! "video/x-raw(memory:NVMM),format=NV12" ! m.sink_0 \
  nvstreammux name=m batch-size=1 width=1280 height=720 ! retailcv ! fakesink
```

Expected:

```
retailcv: batch 100: 1 frames, 0 objects from gie 2
retailcv: batch 200: 1 frames, 0 objects from gie 2
retailcv: batch 300: 1 frames, 0 objects from gie 2
retailcv: EOS after 300 batches
```

0 objects is right: no model runs in this pipeline.

## 5.9 In the app

This part is in `src/main.c`, like any other element:

1. Create it: `gst_element_factory_make("retailcv", "retailcv")`, and add
   it to the "could not be created" check.
2. Optional: `g_object_set(..., "gie-id", 2, NULL)` (2 is already the
   default).
3. Add it to the bin, and to the link call between `sgie_landmarks` and
   the tiler: it must be **before** the tiler, for the same reason as
   your probe (per-camera frames).
4. `make` in the repo root.
5. Run with GStreamer told where your plugin is (path relative to the
   repo root, where you run the app):

```bash
GST_PLUGIN_PATH=plugins/retailcv ./retail-counter rtsp://192.168.1.126:8554/cam1 rtsp://192.168.1.126:8554/cam2 rtsp://192.168.1.126:8554/cam3
```

If you forget `GST_PLUGIN_PATH`, `gst_element_factory_make` returns
NULL and the app stops at "One element could not be created".

Expected: every 100 batches a `retailcv:` line with 3 frames per batch
(3 cameras) and the number of faces in that batch, mixed with your
`[ZONE]` / `[PERSON]` lines.

**Done with Part 5 when** the app runs with `retailcv` in the pipeline
and its face counts go up when people face the camera (cam3, the face
video, should give the most).

---

# Part 6 — blur the faces (`blur` property): changing pixels

Until now `retailcv` only *read* metadata. Here it changes the video
itself: with `blur=true`, every object from `gie-id` (faces) is blurred
in the frame, so everything downstream (OSD, display, Smart Record clips)
sees blurred faces. A "privacy mode", and the same thing `dsexample`'s
`blur-objects` does.

```
… → sgie_landmarks → nvvideoconvert → caps RGBA → retailcv blur=true → tiler → …
```

New in this part:

| topic | what |
|---|---|
| **C++** | OpenCV is C++: the file becomes `gstretailcv.cpp`, built with `g++` |
| **`NvBufSurface`** | what a DeepStream buffer's memory actually is: a description of the batch's frames in GPU memory |
| **map / sync / unmap** | making those frames readable and writable by the CPU, and pushing the changes back |
| **`cv::Mat` without copying** | an OpenCV image header pointing at the frame's own memory |
| **RGBA caps** | OpenCV blurs RGBA directly; NV12 has two planes. The app converts before the element |
| **passthrough off** | the element now modifies data, so the base class must give it a writable buffer |

## 6.1 Rename to C++ and tell clangd

```bash
cd ~/code/retail-counter/plugins/retailcv
mv gstretailcv.c gstretailcv.cpp
```

In `compile_flags.txt`, change the first line `-xc` to `-xc++` and add a
last line `-I/usr/include/opencv4`. Restart nvim (`:LspRestart`).

**C vs C++ in this file.** GObject code is mostly valid C++, with one
catch you will hit as soon as clangd switches to C++: the last argument
of every `g_param_spec_*` call gets flagged.

Why: `G_PARAM_READWRITE` and `G_PARAM_STATIC_STRINGS` are values of the
enum `GParamFlags`. `|` on two enum values gives an `int`. C converts
that `int` back to `GParamFlags` silently; **C++ does not convert an
`int` to an enum without an explicit cast**, so the call no longer
matches the function's parameter type.

Fix: cast the result back to the enum. Do it once with a macro, near
the top of the file (after the enum of property ids):

```c
#define PARAM_FLAGS (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)
```

and in **every** `g_param_spec_*` call (`silent`, `gie-id`, and later
`blur`) replace `G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS` with
`PARAM_FLAGS`:

```c
      g_param_spec_boolean("silent", "Silent", "Don't print buffer counts",
                           FALSE, PARAM_FLAGS));
```

Casts from `void *` (`l_frame->data`) must also be explicit in C++:
yours already are.

## 6.2 Header: the new field

```c
typedef struct _GstRetailCv {
  GstBaseTransform parent;

  gboolean silent;
  gboolean blur;
  guint gie_id;
  guint64 count;
} GstRetailCv;
```

`G_BEGIN_DECLS` / `G_END_DECLS` in your header now matter: in C++ they
become `extern "C"`, so `gst_retailcv_get_type` keeps a plain C name
that GStreamer can find.

## 6.3 Includes

After `#include <gstnvdsmeta.h>`. `nvbufsurface.h` declares
`NvBufSurface` and the map/sync functions; `imgproc` is the OpenCV
module with `GaussianBlur`.

```c
#include "gstretailcv.h"

#include <gstnvdsmeta.h>
#include <nvbufsurface.h>

#include <opencv2/imgproc.hpp>
```

## 6.4 Property id, RGBA caps, the flags macro

Add `PROP_BLUR`. Change the caps to RGBA only. `PARAM_FLAGS` is the
macro from 6.1 (shown again here so the whole top of the file is in one
place).

```c
enum { PROP_0, PROP_SILENT, PROP_GIE_ID, PROP_BLUR };

/* RGBA only: OpenCV can blur it in place (NV12 has two planes) */
#define RETAILCV_CAPS "video/x-raw(memory:NVMM), format=(string)RGBA"

#define PARAM_FLAGS (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)
```

## 6.5 Register `blur` (`class_init`)

After `gie-id`. Optionally update the metadata description to
"Counts and optionally blurs DeepStream objects".

```c
  g_object_class_install_property(
      gobject_class, PROP_BLUR,
      g_param_spec_boolean("blur", "Blur", "Blur the objects from gie-id",
                           FALSE, PARAM_FLAGS));
```

## 6.6 Default and the two `case`s: passthrough follows `blur`

`init`: `self->blur = FALSE;` with the other defaults. Keep
`set_passthrough(trans, TRUE)` there: by default the element doesn't
touch pixels.

`set_property`: the new case also switches passthrough. `blur=true`
means we write into the buffer, so the base class must stop treating us
as passthrough and make sure the buffer we get is writable (if another
element still held a reference to it, it would copy it first).
`blur=false` goes back to the free, no-copy path.

```c
  case PROP_BLUR:
    self->blur = g_value_get_boolean(value);
    /* blurring writes pixels: no longer passthrough */
    gst_base_transform_set_passthrough(GST_BASE_TRANSFORM(self), !self->blur);
    break;
```

`get_property`:

```c
  case PROP_BLUR:
    g_value_set_boolean(value, self->blur);
    break;
```

## 6.7 `blur_frame`: OpenCV on one frame, in place

Put this function **above** `transform_ip`.

What the pieces are:

- **`NvBufSurface`** describes the whole batch: `surfaceList[i]` is frame
  `i`, with its size, `pitch` (bytes per row, often more than
  `width * 4` because rows are padded for the GPU), and later the CPU
  address. `frame->batch_id` says which entry belongs to this
  `NvDsFrameMeta`.
- **`NvBufSurfaceMap`** makes frame `idx` (plane 0: RGBA has one) visible
  to the CPU at `mappedAddr.addr[0]`.
- **`SyncForCpu` before, `SyncForDevice` after.** CPU and GPU have caches;
  without these the CPU may read stale pixels, or the GPU (OSD, encoder)
  may not see the blur. Forgetting one shows up as "the blur doesn't
  appear" or "appears late / flickers".
- **`cv::Mat image(h, w, CV_8UC4, addr, pitch)`** creates an image header
  over that memory: no copy. Writing to `image` writes into the frame.
  Passing `pitch` matters: with `width * 4` instead, every row after the
  first would be shifted.
- **`box &= bounds`** is OpenCV's rectangle intersection: clamps the face
  box to the frame (boxes at the edge can stick out; an ROI outside the
  image would throw an exception).
- **`image(box)`** is again a header, over the face's rectangle only;
  blurring it in place blurs that part of the frame.
- **`GaussianBlur(..., Size(0, 0), sigma)`**: with size 0 OpenCV picks the
  kernel from `sigma`. `sigma` grows with the face width so big faces get
  blurred as hard as small ones.

```c
/* blur, in place, every object of one frame that comes from gie_id */
static void blur_frame(GstRetailCv *self, NvBufSurface *surface,
                       NvDsFrameMeta *frame) {
  guint idx = frame->batch_id;
  NvBufSurfaceParams *params = &surface->surfaceList[idx];

  if (NvBufSurfaceMap(surface, idx, 0, NVBUF_MAP_READ_WRITE) != 0) {
    GST_WARNING_OBJECT(self, "NvBufSurfaceMap failed");
    return;
  }
  NvBufSurfaceSyncForCpu(surface, idx, 0);

  /* a Mat header over the frame's memory: no copy */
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
```

## 6.8 `transform_ip`: get the surface, blur each frame

Two additions to your Part 5 version.

**Before the frame loop**: when blurring, map the `GstBuffer`. In
DeepStream the buffer's memory is not pixels: it is the `NvBufSurface`
struct describing the batch. `GST_ELEMENT_ERROR` posts an error on the
bus (your app's `bus_call` prints it and stops), and returning
`GST_FLOW_ERROR` stops the stream.

```c
  /* the buffer's memory is the NvBufSurface describing the batch */
  NvBufSurface *surface = NULL;
  GstMapInfo map;
  if (self->blur) {
    if (!gst_buffer_map(buf, &map, GST_MAP_READWRITE)) {
      GST_ELEMENT_ERROR(self, STREAM, FAILED, ("could not map buffer"), (NULL));
      return GST_FLOW_ERROR;
    }
    surface = (NvBufSurface *)map.data;
  }
```

**Inside the frame loop, after the object loop**: blur this frame if
there is anything in it. **After the frame loop**: unmap.

```c
    if (surface && frame->obj_meta_list != NULL)
      blur_frame(self, surface, frame);
  }

  if (surface)
    gst_buffer_unmap(buf, &map);
```

Note the two levels of "map": `gst_buffer_map` gets you the
`NvBufSurface` struct (the description), `NvBufSurfaceMap` gets you the
pixels of one frame.

## 6.9 The Makefile for C++

Changes: `opencv4` in `PKGS`; `CXX`/`CXXFLAGS` instead of `CC`/`CFLAGS`;
the `.cpp` file; `-lnvbufsurface` (map/sync live there). The recipe line
still starts with a **Tab**.

```make
DS ?= /opt/nvidia/deepstream/deepstream
PKGS := gstreamer-1.0 gstreamer-base-1.0 opencv4

CXXFLAGS := -Wall -fPIC -I$(DS)/sources/includes $(shell pkg-config --cflags $(PKGS))
LIBS := -shared $(shell pkg-config --libs $(PKGS)) \
        -L$(DS)/lib -lnvdsgst_meta -lnvds_meta -lnvbufsurface -Wl,-rpath,$(DS)/lib

TARGET := libgstretailcv.so

all: $(TARGET)

$(TARGET): gstretailcv.cpp gstretailcv.h Makefile
	$(CXX) $(CXXFLAGS) -o $@ gstretailcv.cpp $(LIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
```

`make clean && make`.

## 6.10 Test outside the app, with real faces

A pipeline that runs the face model on the face video (as a primary,
`process-mode=1`), converts to RGBA, blurs, draws the boxes, and saves
the frames as JPEGs so you can look at them:

```bash
cd ~/code/retail-counter/plugins/retailcv
mkdir -p /tmp/blur && rm -f /tmp/blur/*.jpg
GST_PLUGIN_PATH=. gst-launch-1.0 -e -q \
  uridecodebin uri=file://$HOME/code/retail-counter/media/sample-videos/face-demographics-walking-and-pause.mp4 ! m.sink_0 \
  nvstreammux name=m batch-size=1 width=1280 height=720 ! \
  nvinfer config-file-path=$HOME/code/retail-counter/config/sgie_facenet.txt process-mode=1 ! \
  nvvideoconvert ! "video/x-raw(memory:NVMM),format=RGBA" ! \
  retailcv blur=true ! nvdsosd ! \
  nvvideoconvert ! "video/x-raw,format=I420" ! jpegenc ! \
  multifilesink location=/tmp/blur/f_%05d.jpg max-files=400
```

Expected in the console: `batch 400: 1 frames, 2 objects from gie 2`
etc. and `EOS after 787 batches`. Then open one, e.g. on the PC:

```bash
scp fausto@192.168.1.239:/tmp/blur/f_00500.jpg ~/ && xdg-open ~/f_00500.jpg
```

Both faces inside their red boxes should be blurred, everything else
sharp. Run it once with `blur=false` to compare.

## 6.11 In the app

In `src/main.c`, between `sgie_landmarks` and your `retailcv`:

1. Create an `nvvideoconvert` and a `capsfilter` whose `caps` property is
   `gst_caps_from_string("video/x-raw(memory:NVMM), format=RGBA")`
   (unref the caps after setting them). Add both to the bin and the link
   call: `sgie_landmarks → conv → capsfilter → retailcv → tiler`.
2. `g_object_set(retailcv, "blur", TRUE, NULL)`.
3. Rebuild the app (`make` in the repo root) and run with
   `GST_PLUGIN_PATH=plugins/retailcv` as in 5.9.

The app's display already converts to RGBA later for `nvdsosd`; with the
conversion earlier, the tiler and OSD receive RGBA and the later
conversion has less to do.

**Watch FPS** with 3 cameras: the blur runs on the CPU, once per face
per frame. Many large faces = more CPU time. If it gets slow, that is the
cost of CPU processing in a GPU pipeline, worth noting for Part 7.

**Done with Part 6 when** `blur=true` blurs exactly the faces on all
cameras (including your Smart Record clips), `blur=false` leaves the
video untouched, and you have checked FPS with blurring on.

---

## Part 7 — ONet in the plugin: a model the element owns

Goal: run MTCNN's **ONet** (OpenCV DNN, on the CPU) on every face from
FaceDetect and draw its **5 landmarks** (eyes, nose, mouth corners) onto
the frame. This is the task list's "Agregar modelo ONet al plugin de
OpenCV", after the standalone test in `tools/ONET_TEST.md`.

What is new compared with the blur:

- **A resource the element owns while it runs:** the network is loaded in
  `start` and freed in `stop` (not per frame, not at creation).
- **A C++ object in a C struct**, behind a `gpointer`.
- **OpenCV exceptions** (`try`/`catch`) turned into a GStreamer error.
- **Inference on the CPU inside a GPU pipeline**, and what it costs.

Tested on this Jetson with the face video (7.10): the dots land on the
eyes, nose and mouth corners; ONet takes **about 4–5 ms per face** on the
CPU; a wrong model folder stops the pipeline with
`could not load ONet from "/nowhere"`.

---

## 7.1–7.3 Already in the code

These three steps are in `gstretailcv.h` / `.cpp` already; read them so
the rest makes sense.

**7.1 `onet_blob`:** the preprocessing from `tools/onet_test.cpp`, with
`COLOR_RGBA2RGB` (the plugin's frames are RGBA) and the transpose always
on. Marked `G_GNUC_UNUSED` until 7.6 calls it.

**7.2 Two properties:** `onet` (boolean) and `onet-dir` (string, default
`models/onet`). A string property means the struct **owns its copy**:
`set_property` does `g_free` of the old value then `g_value_dup_string`;
`get_property` does `g_value_set_string` (the GValue copies); `init`
does `g_strdup("models/onet")`; a new `finalize` frees it when the object
is destroyed, then chains up. `update_passthrough()` keeps the element
passthrough only while both `blur` and `onet` are off.

**7.3 The network member:**

```c
gpointer net; /* cv::dnn::Net *, loaded in start, freed in stop */
```

`gpointer` and not `cv::dnn::Net *` because the header is C (inside
`G_BEGIN_DECLS`, no OpenCV include). The `.cpp` casts it:
`(cv::dnn::Net *)self->net`. `init` sets it to `NULL`.

---

## 7.4 Header: two counters for the timing

```c
  guint64 onet_faces;  /* faces run through ONet since the last print */
  gint64 onet_us;      /* time spent in forward() for them, microseconds */
```

after `net`. `gint64` because `g_get_monotonic_time()` returns one.

---

## 7.5 `start` loads the network, `stop` frees it

`GstBaseTransform` calls `start` when the element goes from READY to
PAUSED (the pipeline is starting) and `stop` on the way back. That is the
place for resources that live **as long as the element runs**: opened
once, used by every buffer, released once.

Replace `gst_retailcv_start` with:

```c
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
```

and add `stop` right after it:

```c
static gboolean gst_retailcv_stop(GstBaseTransform *trans) {
  GstRetailCv *self = GST_RETAILCV(trans);
  delete (cv::dnn::Net *)self->net;
  self->net = NULL;
  return TRUE;
}
```

Line by line:

- **`if (!self->onet) return TRUE;`**: no ONet, nothing to load; the
  element still starts (for `blur`).
- **`g_build_filename(dir, file, NULL)`**: joins path parts with the
  right separator; returns a new string you `g_free`.
- **`try { … } catch (const cv::Exception &e)`**: OpenCV reports errors by
  **throwing** (a missing file, a broken prototxt). An exception that
  escapes into GStreamer's C code would kill the program, so it is caught
  here and logged. `e.what()` is OpenCV's message.
- **`new cv::dnn::Net(net)`**: copies the handle onto the heap (the copy
  shares the loaded network, like `cv::Mat`), so it outlives this
  function. The local `net` goes away at the `}`; the heap one stays in
  `self->net` until `stop`.
- **`GST_ELEMENT_ERROR(self, RESOURCE, NOT_FOUND, (msg), (debug))`**: posts
  an **error message on the bus**: your app's bus callback prints it and
  stops. The first text is for users, the second for debugging.
- **`return self->net != NULL;`**: `FALSE` from `start` makes the state
  change fail: the pipeline refuses to start. Better than running and
  drawing nothing.
- **`stop`**: `delete` runs the `Net` destructor (frees the weights).
  Casting back from `gpointer` is needed so C++ knows which destructor.
  `delete NULL` is allowed and does nothing.

Register `stop` like `start`: a forward declaration at the top
(`static gboolean gst_retailcv_stop(GstBaseTransform *trans);`) and in
`class_init`:

```c
  trans_class->stop = GST_DEBUG_FUNCPTR(gst_retailcv_stop);
```

---

## 7.6 One map per frame: split `blur_frame`

The blur and ONet both need the frame as a `cv::Mat`. Mapping and
syncing twice would be wasteful, so split `blur_frame` into **the effect**
and **the mapping**.

**a) `blur_frame` becomes `blur_objects`:** it gets the `cv::Mat` instead
of the surface. Keep only the object loop; the map/sync/Mat lines and
the sync/unmap at the end move to 7.6 c:

```c
static void blur_objects(GstRetailCv *self, cv::Mat &image,
                         NvDsFrameMeta *frame) {
  cv::Rect bounds(0, 0, image.cols, image.rows);

  for (NvDsMetaList *l_obj = frame->obj_meta_list; l_obj != NULL;
       l_obj = l_obj->next) {
    /* … unchanged: skip other gie ids, box &= bounds, GaussianBlur … */
  }
}
```

`cv::Mat &image` is a reference: the function works on the caller's
Mat (and so on the frame's pixels).

**b) ONet on each face**, after `blur_objects`:

```c
/* the square around the box's centre (ONet expects square faces),
 * clipped to the image */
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
```

- **`square_box`**: FaceDetect's boxes are taller than wide; ONet was
  trained on squares (MTCNN makes every box square before ONet). The
  square has the box's centre and its longer side. `& bounds` clips it
  to the image (a face at the edge gives a smaller, non-square box;
  ONet copes). `MAX` is GLib's macro.
- **`static const std::vector<…> names`**: `static` inside a function =
  built once, on the first call, then reused.
- **`net->` instead of `net.`**: `net` is a pointer now.
- **`image(box)`**: a ROI, no copy; `onet_blob` reads it and makes its own
  small copies (`cvtColor`, `resize`), so the frame is not touched.
- **The timing**: `g_get_monotonic_time()` (microseconds, never jumps
  backwards like the wall clock) around `setInput` + `forward` only.
- **`prob[1] < 0.5f`**: here ONet adds something FPENet cannot: a second
  opinion. A face box ONet rejects gets no dots.
- **Points in frame coordinates**: the same as the bonus in
  `ONET_TEST.md`: box corner + fraction × box size.
- **`cv::Scalar(0, 255, 0, 255)`**: the Scalar follows the **Mat's
  channel order**. The test drew on a BGR image, so red was
  `(0, 0, 255)`; this frame is RGBA, so this is green, opaque.

**c) `process_frame`: map once, run the effects, unmap**, after
`draw_landmarks`. The body is the old `blur_frame`'s first and last lines
around two calls:

```c
/* one frame of the batch: map it once, run the effects, unmap */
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

  /* landmarks first: ONet must see the face before it is blurred */
  if (self->onet && self->net)
    draw_landmarks(self, image, frame);
  if (self->blur)
    blur_objects(self, image, frame);

  NvBufSurfaceSyncForDevice(surface, idx, 0);
  NvBufSurfaceUnMap(surface, idx, 0);
}
```

Now remove `G_GNUC_UNUSED` from `onet_blob` (and that part of its
comment): `draw_landmarks` uses it.

---

## 7.7 `transform_ip`: map when any effect is on

Three small changes:

1. Map the buffer when **either** effect is on:
   ```c
     if (self->blur || self->onet) {
   ```
2. In the frame loop, call the new function:
   ```c
       if (surface && frame->obj_meta_list != NULL)
         process_frame(self, surface, frame);
   ```
3. Print the ONet timing with the buffer count (replace the two lines
   after `self->count++;`):
   ```c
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
   ```
   The counters are reset after each print, so each line is the average
   of the last 100 buffers.

---

## 7.8 Includes and build

`#include <opencv2/dnn.hpp>` is already there (7.1). The Makefile needs
nothing new: `pkg-config --libs opencv4` already links `opencv_dnn`.

```bash
make
GST_PLUGIN_PATH=. gst-inspect-1.0 retailcv | grep -A2 onet
```

---

## 7.9 Check the error path first

A wrong folder must stop the pipeline with a clear message:

```bash
GST_PLUGIN_PATH=. gst-launch-1.0 -q uridecodebin uri=file://$HOME/code/retail-counter/media/sample-videos/face-demographics-walking-and-pause.mp4 ! m.sink_0 nvstreammux name=m batch-size=1 width=1280 height=720 ! nvvideoconvert ! "video/x-raw(memory:NVMM),format=RGBA" ! retailcv onet=true onet-dir=/nowhere ! fakesink
```

Expected: `ERROR: from element …/GstRetailCv:retailcv0: could not load
ONet from "/nowhere"` and the pipeline does not start.

---

## 7.10 Test outside the app, with real faces

The same test as 6.10, with `onet=true` instead of `blur=true` (the
model folder as an absolute path, because this runs from the plugin
folder):

```bash
mkdir -p /tmp/onet && rm -f /tmp/onet/*.jpg
R=$HOME/code/retail-counter
GST_PLUGIN_PATH=. gst-launch-1.0 -e -q uridecodebin uri=file://$R/media/sample-videos/face-demographics-walking-and-pause.mp4 ! m.sink_0 nvstreammux name=m batch-size=1 width=1280 height=720 ! nvinfer config-file-path=$R/config/sgie_facenet.txt process-mode=1 ! nvvideoconvert ! "video/x-raw(memory:NVMM),format=RGBA" ! retailcv onet=true onet-dir=$R/models/onet ! nvdsosd ! nvvideoconvert ! "video/x-raw,format=I420" ! jpegenc ! multifilesink location=/tmp/onet/f_%05d.jpg max-files=200
```

Tested output (it ends with the EOS line):

```
retailcv: 800 buffers
retailcv: ONet 4.76 ms per face (200 faces)
…
retailcv: EOS after 1091 buffers
```

`max-files=200` keeps the last 200 frames; `/tmp/onet/f_01000.jpg` shows
the woman's face with 5 green dots on the eyes, nose tip and mouth
corners.

---

## 7.11 In the app

In `src/main.c`, where you set `retailcv`'s properties:

```c
g_object_set(G_OBJECT(retailcv), "blur", FALSE, "onet", TRUE,
             "onet-dir", "models/onet", NULL);
```

`gie-id` already defaults to 2 (FaceDetect). `models/onet` is relative to
where the app runs: the repo root, like the `config/` paths. Rebuild the
app and run it with the cameras.

**What to look at:**

- On cam3: ONet's 5 green dots next to FPENet's 80 red points, on the same
  faces: two landmark models, compared live.
- The `ONet … ms per face` lines, and the app's FPS with `onet` on and
  off. About 5 ms per face on the CPU, per frame, per face: with several
  faces on several cameras that adds up fast. FPENet runs in TensorRT on
  the GPU for many faces in one batch. That is the measured answer to
  "why `nvinfer` when OpenCV can run models too".

**Done with Part 7 when** the dots sit on the right places on every face,
a wrong `onet-dir` stops the app with a clear error, and you can explain
where the network is created and destroyed, and what it costs per face.
