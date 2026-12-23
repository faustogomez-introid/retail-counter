# ONet standalone test (OpenCV DNN, no DeepStream)

Goal: run MTCNN's **ONet** on one face image with OpenCV and draw its 5
landmarks. This proves the model and the preprocessing work before ONet
goes into the `retailcv` plugin (plan §15.6, then §15.7 / GUIDE Part 7).

You type the code below into `tools/onet_test.cpp`, part by part; each
part explains the OpenCV it uses. The code was tested on this Jetson
(results at the end).

In this folder:

- `onet_test.cpp`: empty, yours
- `face.jpg`: a **square 104×104 face crop** (forehead to chin) from cam3's
  video at 12 s. Square on purpose: no square-cropping logic yet.
- `frame.jpg`: the full 768×432 frame it came from; the face is at
  `x=334, y=132, 104×104` (for the bonus part).
- `compile_flags.txt`: tells clangd this is C++ with OpenCV (autocomplete)
- `Makefile`: `make`, `make run`, `make run-notr`, `make clean`

Both images come from Intel's `face-demographics-walking-and-pause.mp4`
(CC-BY 4.0, see `docs/LEARNING_PLAN.md` §2). Everything is built and run **from
this folder** (`tools/`) with its `Makefile`; paths in the code are
relative to it (the model is in `../models/onet/`).

---

## Part 0 — ONet in one paragraph

MTCNN is three networks in a row: PNet proposes faces, RNet refines them,
**ONet** gives the final answer for one face crop. Here FaceDetect will
play PNet + RNet; ONet only looks at faces already found.

| | |
|---|---|
| input | `data`, 1×3×48×48, **RGB**, `(pixel − 127.5) × 0.0078125` |
| `prob1` | 2 floats: (not face, face) → `[1]` is the face score |
| `conv6-2` | 4 floats: box corrections (not used here) |
| `conv6-3` | 10 floats: **x1…x5, then y1…y5**, as fractions of the crop |
| point order | left eye, right eye, nose, left mouth corner, right mouth corner |

**Quirk:** the original models were trained in MATLAB, which stores images
column by column, so the crop must be **transposed** (rows ↔ columns)
before it goes in. `nvinfer` cannot do that; OpenCV can, in one call.

---

## Part 1 — Get the model

From the repo root:

```bash
cd models/onet
wget https://raw.githubusercontent.com/jkjung-avt/tensorrt_demos/master/mtcnn/det3_relu.prototxt
wget https://raw.githubusercontent.com/jkjung-avt/tensorrt_demos/master/mtcnn/det3_relu.caffemodel
cd ../..
```

A **Caffe** model is two files: the `.prototxt` is the network's
**structure** (text: layers, sizes, names; open it), the `.caffemodel` is
the trained **weights** (binary, ~1.5 MB). At the top of the prototxt you
see the input `data` 1×3×48×48; at the end the three output layers
`prob1`, `conv6-2`, `conv6-3`. (`models/` is gitignored. The `_relu` files
replace PReLU with ReLU + Scale + Eltwise, an old TensorRT workaround;
OpenCV reads them fine.)

---

## Part 2 — Includes and paths

```c
#include <cstdio>
#include <opencv2/dnn.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

/* paths relative to tools/: run from this folder (make run) */
#define PROTOTXT "../models/onet/det3_relu.prototxt"
#define CAFFEMODEL "../models/onet/det3_relu.caffemodel"
```

OpenCV is split into **modules**, one header each. You only include what
you use:

| header | module | what you use from it |
|---|---|---|
| `opencv2/imgcodecs.hpp` | image files | `cv::imread`, `cv::imwrite` |
| `opencv2/imgproc.hpp` | image processing | `cv::cvtColor`, `cv::resize`, `cv::circle` |
| `opencv2/dnn.hpp` | neural networks | `cv::dnn::Net`, `readNetFromCaffe`, `blobFromImage` |

Everything lives in the `cv` namespace (`cv::dnn` for the network part).
`cv::Mat`, the image type, comes in with any of them. The build links the
matching libraries (`-lopencv_dnn`, …) through `pkg-config`, Part 8.
The paths start with `../` because the program runs in `tools/` and the
model is in `models/onet/` one level up.

---

## Part 3 — `cv::Mat`: what an image is in OpenCV

Before the code, the one type everything uses. A `cv::Mat` is a **header**
(rows, cols, type, a pointer to the pixels, a reference count) plus the
**pixel data**. You already met it in the blur plugin; the rules again:

- `cv::Mat b = a;` copies **the header only**: `a` and `b` share the same
  pixels (reference counted: the data is freed when the last header goes).
- `a.clone()` copies the pixels.
- `a(cv::Rect(x, y, w, h))` is a **ROI**: a header pointing into `a`'s
  pixels, no copy.
- Most functions take `(src, dst, …)` and **allocate `dst` for you** with
  the right size and type. You declare an empty `cv::Mat dst;` and pass it.
- Type: `CV_8UC3` = 8-bit unsigned, 3 channels (a colour JPEG);
  `.cols`, `.rows`, `.channels()` give the size.
- **Colour order is BGR**, not RGB: `cv::imread` gives you blue first.
  Historical (old camera APIs); every OpenCV user trips on it once.

---

## Part 4 — Preprocessing: from a face to ONet's input

Put this function above `main`:

```c
/* ONet's input: 48x48 RGB, transposed, (pixel - 127.5) * 0.0078125 */
static cv::Mat onet_blob(const cv::Mat &face_bgr, bool transpose) {
  cv::Mat rgb, small;
  cv::cvtColor(face_bgr, rgb, cv::COLOR_BGR2RGB);
  cv::resize(rgb, small, cv::Size(48, 48));
  if (transpose)
    cv::transpose(small, small);
  return cv::dnn::blobFromImage(small, 0.0078125, cv::Size(),
                                cv::Scalar(127.5, 127.5, 127.5), false, false);
}
```

Line by line:

- **`const cv::Mat &face_bgr`**: a C++ **reference** (`&`): the function
  works on the caller's Mat without copying the header, and `const`
  promises not to change it. Like `const cv::Mat *` without the `*` and
  `->` syntax.
- **`cv::cvtColor(src, dst, code)`**: colour conversion. `COLOR_BGR2RGB`
  swaps the first and third channel. ONet was trained on RGB; feeding BGR
  would give it blue-skinned faces.
- **`cv::resize(src, dst, cv::Size(48, 48))`**: scale to exactly 48×48
  (bilinear by default). `cv::Size` is `(width, height)`: **width first**,
  unlike `rows, cols`.
- **`cv::transpose(src, dst)`**: swaps rows and columns (a mirror along
  the diagonal). `src` and `dst` can be the same Mat. This is the MATLAB
  quirk; the `bool` lets you switch it off for the experiment in Part 9.
- **`cv::dnn::blobFromImage(image, scalefactor, size, mean, swapRB, crop)`**
  turns an image into the network's input tensor ("blob"):
  - subtracts `mean` from each channel, then multiplies by `scalefactor`:
    `(pixel − 127.5) × 0.0078125` maps 0…255 to about −1…+1, the range
    ONet was trained with (0.0078125 = 1/128)
  - `cv::Size()` (empty) = keep the size (already 48×48)
  - `swapRB=false`: no R↔B swap (you already did it with `cvtColor`;
    `true` here would be the shortcut)
  - `crop=false`: no centre crop
  - reorders the memory from **HWC** (row by row, each pixel R G B — how
    images are stored) to **NCHW** (all R values, then all G, then all B,
    with a batch dimension in front — how networks want it). The result
    is a 4-D Mat of floats: 1×3×48×48.

---

## Part 5 — Load the network and the face

Start `main`:

```c
int main(int argc, char **argv) {
  bool transpose = !(argc > 1 && std::string(argv[1]) == "--no-transpose");

  cv::dnn::Net net = cv::dnn::readNetFromCaffe(PROTOTXT, CAFFEMODEL);
  if (net.empty()) {
    fprintf(stderr, "could not load %s / %s\n", PROTOTXT, CAFFEMODEL);
    return 1;
  }

  cv::Mat face = cv::imread("face.jpg");
  if (face.empty()) {
    fprintf(stderr, "could not read face.jpg\n");
    return 1;
  }
  printf("face: %dx%d, %d channels\n", face.cols, face.rows, face.channels());
```

- **`transpose`**: `true` unless you run `onet_test --no-transpose`.
  `std::string(argv[1]) == "…"` compares text (in C you would use
  `strcmp`; `std::string` has `==`).
- **`cv::dnn::readNetFromCaffe(prototxt, caffemodel)`** parses both files
  and builds the network in memory. `cv::dnn::Net` is a handle (like
  `cv::Mat`, copying it shares the same network). On failure OpenCV
  usually **throws an exception** with a clear message; `net.empty()`
  covers the quiet case.
- **`cv::imread(path)`** decodes the JPEG into a BGR `CV_8UC3` Mat. It does
  **not** throw on a wrong path: it returns an empty Mat, hence the check.

---

## Part 6 — Run ONet

```c
  net.setInput(onet_blob(face, transpose));
  std::vector<cv::Mat> outs;
  std::vector<cv::String> names = {"prob1", "conv6-2", "conv6-3"};
  net.forward(outs, names);

  const float *prob = outs[0].ptr<float>();
  const float *marks = outs[2].ptr<float>();
  printf("transpose: %s, face score: %.3f\n", transpose ? "yes" : "no", prob[1]);
```

- **`net.setInput(blob)`**: hands the blob to the input layer (the only
  one, `data`).
- **`net.forward(outs, names)`**: runs the network once and fills `outs`
  with one Mat per requested layer, **in the order of `names`**. Asking by
  name is like your FPENet code finding layers by name: robust to order.
  `std::vector` is C++'s growable array; `{…}` fills it.
- **`outs[k].ptr<float>()`**: a `float *` to the Mat's first value. The
  `<float>` is a C++ **template argument**: you tell `ptr` what type the
  data is (the blob outputs are `CV_32F`, 32-bit floats). From here on it
  is plain C: `prob[1]`, `marks[i]`. Same idea as casting
  `out_buf_ptrs_host[i]` to `float *` in your FPENet probe.
- **`prob[1]`**: index 1 of `prob1` = probability that this is a face.

---

## Part 7 — Draw the 5 points and save

```c
  const int scale = 4;
  cv::Mat big;
  cv::resize(face, big, cv::Size(), scale, scale);
  const char *names5[5] = {"left eye", "right eye", "nose", "left mouth",
                           "right mouth"};
  for (int i = 0; i < 5; i++) {
    float x = marks[i] * face.cols;
    float y = marks[i + 5] * face.rows;
    printf("  %-11s (%5.1f, %5.1f)\n", names5[i], x, y);
    cv::circle(big, cv::Point(x * scale, y * scale), 4, cv::Scalar(0, 0, 255),
               -1);
  }
  const char *out = transpose ? "face_onet.jpg" : "face_onet_notr.jpg";
  cv::imwrite(out, big);
  printf("wrote %s\n", out);
  return 0;
}
```

- **`cv::resize(face, big, cv::Size(), 4, 4)`**: the other form of
  `resize`: empty size + scale factors fx, fy. 104×104 → 416×416, so the
  dots are visible.
- **The coordinates**: `conv6-3` gives fractions of the crop (0…1);
  × `face.cols` / `face.rows` gives pixels in the 104×104 face; × `scale`
  gives pixels in the enlarged image. The x values are `marks[0…4]`, the
  y values `marks[5…9]`: not interleaved (x, y, x, y) like FPENet's.
- **`cv::circle(img, center, radius, color, thickness)`** draws **into**
  `img` (no dst). `cv::Point(x, y)` is a 2-D integer point (the floats are
  rounded). `cv::Scalar(0, 0, 255)` is the colour **in BGR**: red.
  Thickness `-1` = filled.
- **`cv::imwrite(path, img)`**: the extension picks the format (`.jpg` →
  JPEG). It goes to this folder (ignored by git, `make clean` removes it).

---

## Part 8 — Build and run

```bash
cd tools
make run
```

The `Makefile` runs `g++ -Wall $(pkg-config --cflags opencv4) -o onet_test
onet_test.cpp $(pkg-config --libs opencv4)`: `--cflags` gives
`-I/usr/include/opencv4`, `--libs` the `-lopencv_…` libraries, which go
**after** the source file (the linker reads left to right). The binary
`onet_test` and the result images stay in `tools/`, ignored by git.

Expected (tested):

```
face: 104x104, 3 channels
transpose: yes, face score: 1.000
  left eye    ( 35.7,  32.8)
  right eye   ( 74.1,  32.6)
  nose        ( 54.9,  54.8)
  left mouth  ( 38.8,  73.0)
  right mouth ( 70.5,  73.7)
wrote face_onet.jpg
```

Copy `tools/face_onet.jpg` to the PC (`scp`) and look: dots on both eyes
(behind the glasses), the nose tip and both mouth corners.

---

## Part 9 — The experiment: without the transpose

```bash
make run-notr
```

Tested result: **face score 0.013** (instead of 1.000), and the points
drift: the eyes lower and to the left, the mouth corners towards the chin.
Same image, same weights: only the preprocessing changed.

That is the lesson of this test: **the input must be prepared exactly as
in training** (colour order, size, normalization, layout, here even the
transpose). And it is why ONet goes in the OpenCV plugin rather than in
`nvinfer`: `nvinfer`'s preprocessing has no transpose option, the plugin
controls every step.

---

## Bonus — like the plugin will do it

The plugin will not have a face JPEG: it will have the whole frame and a
box from FaceDetect. Try that here:

1. `cv::Mat frame = cv::imread("frame.jpg");`
2. `cv::Mat face = frame(cv::Rect(334, 132, 104, 104));` (a ROI: a view
   into `frame`, no copy, like the blur code)
3. pass that `face` to `onet_blob` (unchanged)
4. draw on `frame`, in **frame** coordinates:
   `x = 334 + marks[i] * 104`, `y = 132 + marks[i + 5] * 104`

That is exactly what `retailcv` will do for every face: ROI from the box,
`onet_blob`, `forward`, points back to frame coordinates.

---

## If something goes wrong

- **An exception at `readNetFromCaffe`**, or `could not load`: run from
  `tools/` (`make run`); check both files downloaded (caffemodel ~1.5 MB, not a small
  HTML error page).
- **`could not read face.jpg`**: same, run from `tools/`.
- **`forward` complains about a layer name**: `prob1`, `conv6-2`,
  `conv6-3` (with dashes), as in the prototxt.
- **Score near 0**: check the colour order (RGB), the transpose and the
  blob arguments; all three must match training (Part 9).
- **Link errors (`undefined reference to cv::…`)**: the libraries must
  come after the source file in the `g++` line (the `Makefile` does it).
