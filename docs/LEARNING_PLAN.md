# Learning plan

A running log of the plan for `retail-counter`: what to build, in what order and
why, plus the step-by-step instructions for each stage. New stages are appended
as the project advances.

**Hardware:** Jetson Xavier NX · JetPack 5 (L4T R35.3.1) · DeepStream 6.2 ·
TensorRT 8.5.2 · CUDA 11.4

---

## 1. Order of work

Stages of `retail-counter`, in build order. The third column links each one to
the assigned task list.

| # | Stage | Task list item | Status |
|---|---|---|---|
| 0 | File in, video out (`uridecodebin → nvstreammux → sink`) | — | done |
| 1 | **Inference + OSD** with PeopleNet | `deepstream-test1` + "engines, config, NvInfer… PeopleNet" | done |
| 2 | Probe: count people per frame | `deepstream-test1` | done (people + faces, by `unique_component_id`) |
| 3 | Tracker (`nvtracker`), then a secondary model | `deepstream-test2` | done (NvDCF_perf, 640×384, unique people) |
| 4 | JPEG thumbnails of new people | `deepstream-image-meta-test` | done (§8; first-crop filter still open) |
| 5 | Zones (ROIs) + custom metadata (time in zone) | `deepstream-user-metadata-test` | done (§11; closing steps §11.4 skipped) |
| 6 | Multiple sources, `nvmultistreamtiler` | `deepstream-test3` | done (1–4 sources, tiled) |
| 7 | RTSP input (simulated cameras), RTSP output / save to file in H.265 | `deepstream-test3` + test1–3 variants | simulated cameras, reading and event clips (§9) done; continuous recording (§7.4) later |
| 8 | Graphviz pipeline graphs | `GST_DEBUG_DUMP_DOT_DIR` | done (§12) |
| 9 | Raw tensor output + custom parsing | `deepstream-infer-tensor-meta-test` | done (§13) |
| 10 | PeopleNet → FaceDetect (§4, moved up) | "Programación de pipeline… PeopleNet->FaceDetect" | done |
| 10b | **Two sources:** YoloV5 → Tracker → FaceDetect → FacialLandmarks (see below) | "Programación de pipeline con dos sources…" | done (YOLOv5 §10, FPENet §13) |
| 11 | OpenCV plugin, ONet (MTCNN) as secondary | `deepstream-opencv-test` | plugin intro done (`plugins/retailcv`, Parts 1–6); ONet next (§15) |
| 12 | Pose estimation (ResNet18 / DenseNet) | `deepstream_pose_estimation` | done (run, live window, outputs understood; repo in `~/code/deepstream_pose_estimation`) |
| 13 | Primary → secondary classifier on a fixed ROI | "Generar Pipeline: Primario… Secundario… ROI estático" | next (§14: CarColor on cars in a drive-thru lane, cam 4) |

### Why this order

- **Inference before RTSP.** `uridecodebin` already accepts `rtsp://` URIs, so
  RTSP *input* is nearly free and only matters once there are several sources
  (stage 6). RTSP/H.265 *output* only changes the end of the pipeline
  (`nvv4l2h265enc → rtph265pay` or a file) and is optional.
- **PeopleNet from the start**, not the sample's `Primary_Detector` (resnet10:
  car / bicycle / person / roadsign), which is weak on people indoors. The task
  list moves to PeopleNet anyway, so the config is written once.

### The two-source task: YoloV5 → FaceDetect → FacialLandmarks → Tracker

"Two sources" = **two video inputs** (cameras/files), not two model chains.
Both streams go through **the same chain**: `nvstreammux` batches one frame
from each source (`batch-size=2`) and every model processes both in one GPU
pass. Each `NvDsFrameMeta` carries `source_id` (0 or 1).

```
 source 0 ─┐
           ├─► nvstreammux ─► YoloV5 ─► nvtracker ─► FaceDetect ─► FacialLandmarks ─► tiler ─► osd ─► sink
 source 1 ─┘  (batch 2)      (primary)               (secondary)    (secondary)       (2 views, 1 window)
```

| Part | Notes |
|---|---|
| YoloV5 (primary) | 80 COCO classes, `person` = 0. Export + custom bbox parser library from DeepStream-Yolo (`parse-bbox-func-name`, `custom-lib-path`) |
| Tracker | Listed last in the task, but placed **right after the primary** so secondaries work on tracked people with an `object_id` |
| FaceDetect | Same as §4, `operate-on-class-ids=0` |
| FacialLandmarks (FPENet) | 80 points per face, runs on FaceDetect's faces; `network-type=100` + `output-tensor-meta=1`, points decoded in a probe (stage 9) |
| Two sources + tiler | `deepstream-test3` (stage 6): `sink_0`/`sink_1`, `nvmultistreamtiler` |

Build it one part at a time, testing after each:

1. Tracker on the current pipeline (stage 3, §5).
2. Two sources + tiler, still with PeopleNet (stage 6).
3. Replace PeopleNet with YoloV5 (DeepStream-Yolo).
4. FacialLandmarks, after `deepstream-infer-tensor-meta-test` (stage 9).

### Metadata features (from the task list)

All three are about getting your own data into or out of DeepStream's metadata.

| Task list item | Feature | Use in this project | When |
|---|---|---|---|
| `deepstream-user-metadata-test` | Attaching your own data (`NvDsUserMeta`) to a frame or object, with copy/release functions, and reading it downstream | Carry "person 17 has been in the checkout zone for 42 s" through the pipeline | Once zones exist (stage 5) |
| `deepstream-image-meta-test` | GPU JPEG encoding of frames / object crops (`nvds_obj_enc_*`) attached as metadata | Snapshot of each person on entry; visual check of boxes | Right after the tracker (stage 4) |
| `deepstream-infer-tensor-meta-test` | `output-tensor-meta=1`: get the raw network output and decode it yourself in a probe | Needed for ONet, FacialLandmarks, Pose — not for PeopleNet | Just before those models (stage 9) |

---

## 2. Test footage

| File | Use |
|---|---|
| `media/sample_720p.h264` | Street, people + cars, 1280×720. PeopleNet should box people and ignore cars. Committed. |
| `media/sample-videos/face-demographics-walking.mp4` | **Current demo.** People walking towards the camera with visible faces, 768×432, 12 fps, 61 s. Used for PeopleNet → FaceDetect (§4). |
| `media/sample-videos/*.mp4` | Rest of Intel's set: `store-aisle-detection`, `people-detection`, `one-by-one-person-detection`, `worker-zone-detection`, `classroom`, … |

`media/sample-videos/` is a shallow clone of
<https://github.com/intel-iot-devkit/sample-videos> (CC-BY 4.0, credit Intel
if redistributed). It is in `.gitignore`; to recreate it:

```bash
cd ~/code/retail-counter/media
git clone --depth 1 https://github.com/intel-iot-devkit/sample-videos.git
```

Checked and **not useful**: DeepStream's own `sample_cam6.mp4` and
`sample_office.mp4` are fisheye footage (for the dewarper sample);
`sample_walk.mov` is for pose estimation.

Other sources for real store footage later:

| Source | Notes |
|---|---|
| Pexels / Pixabay with `?orientation=landscape` ("supermarket", "grocery store", "store aisle") | Free licence; avoid portrait phone clips |
| CAVIAR dataset (Edinburgh) | Real shopping-centre corridor CCTV, 384×288, has ground truth |
| Own phone recording | Phone horizontal, held high, aim down at an aisle or doorway |

Look for: a **high camera angled down** (what PeopleNet was trained on), many
people, people crossing in front of each other (tests the tracker).

Copy from the PC: `scp store.mp4 fausto@192.168.1.239:~/code/retail-counter/media/`

---

## 3. Stage 1 — Inference with PeopleNet

### 3.1 Download the model

Version **`pruned_quantized_decrypted_v2.3.3`**: plain ONNX (no
`tlt-model-key`), 8 MB, ships the INT8 calibration table. ResNet34
DetectNet_v2, 3 classes: `person`, `bag`, `face`.

```bash
cd ~/code/retail-counter
mkdir -p models/peoplenet config
cd models/peoplenet
wget --content-disposition 'https://api.ngc.nvidia.com/v2/models/nvidia/tao/peoplenet/versions/pruned_quantized_decrypted_v2.3.3/zip' -O peoplenet.zip
unzip peoplenet.zip && rm peoplenet.zip
ls   # labels.txt  nvinfer_config.txt  resnet34_peoplenet_int8.onnx  resnet34_peoplenet_int8.txt
```

### 3.2 Config: `config/pgie_peoplenet.txt`

The zip's `nvinfer_config.txt` only has the model-specific values; the rest is
added here. Paths are **relative to the config file**.

> **GKeyFile rule:** comments must be on their own line. A trailing
> `value  # comment` is read as part of the value and fails with
> *"value that cannot be interpreted"*.

```ini
[property]
gpu-id=0

# --- preprocessing (from NVIDIA's nvinfer_config.txt) ---
# 1/255: pixels 0-255 -> 0-1
net-scale-factor=0.00392156862745098
# 0 = RGB
model-color-format=0
# C;H;W of the network input
infer-dims=3;544;960
maintain-aspect-ratio=0

# --- model files ---
onnx-file=../models/peoplenet/resnet34_peoplenet_int8.onnx
int8-calib-file=../models/peoplenet/resnet34_peoplenet_int8.txt
labelfile-path=../models/peoplenet/labels.txt
model-engine-file=../models/peoplenet/resnet34_peoplenet_int8.onnx_b1_gpu0_int8.engine

# --- how to run it ---
# must match nvstreammux batch-size
batch-size=1
# 0=FP32 1=INT8 2=FP16
network-mode=1
# 0 = detector
network-type=0
num-detected-classes=3
# this nvinfer's ID (matters once a secondary is added)
gie-unique-id=1
# infer every frame (raise later to save GPU)
interval=0

# --- output parsing (DetectNet_v2: coverage grid + bbox grid) ---
output-blob-names=output_cov/Sigmoid:0;output_bbox/BiasAdd:0
# 2 = NMS
cluster-mode=2

[class-attrs-all]
# minimum confidence
pre-cluster-threshold=0.4
nms-iou-threshold=0.5
topk=20
```

Paths inside the config are resolved **relative to the config file**; the
`config-file-path` passed from C is relative to the **current directory**
(`"config/pgie_peoplenet.txt"`; `~` is not expanded outside a shell).

No `parse-bbox-func` needed: DetectNet_v2 is what `nvinfer`'s built-in parser
decodes by default.

### 3.3 Test from the command line first

Proves the model + config work before any C changes.

```bash
export DISPLAY=:1 XAUTHORITY=/run/user/1000/gdm/Xauthority
cd ~/code/retail-counter
gst-launch-1.0 \
  uridecodebin uri=file://$PWD/media/sample_720p.h264 ! m.sink_0 \
  nvstreammux name=m batch-size=1 width=1280 height=720 ! \
  nvinfer config-file-path=config/pgie_peoplenet.txt ! \
  nvvideoconvert ! nvdsosd ! nv3dsink
```

- **First run takes several minutes** with no output: TensorRT builds the INT8
  engine and saves it as `.engine` next to the ONNX. Later runs start in
  seconds. (`*.engine` is already in `.gitignore`.)
- Expected: boxes on people, none on cars.
- **Error about `output-blob-names`:** during the engine build `nvinfer` prints
  the network's layer names; copy the exact output names from there.

### 3.4 Port it to `main.c`

1. Create `nvinfer` (`"primary-nvinference-engine"`) and `nvdsosd`; set
   `config-file-path` on `nvinfer`.
2. Link `streammux → pgie → nvvidconv → nvosd → sink`.
3. Fix `nvstreammux`:
   - `width`/`height` → `1280`/`720` (the video's real size; 640×480 squashes
     frames and distorts boxes).
   - `live-source` → `0` for files (`1` only for RTSP / cameras; `1` on a file
     can cause stutter and dropped frames).
4. Decide whether `models/` is committed or downloaded (8 MB — either works;
   the step above makes it reproducible).

**Done when:** `./retail-counter media/sample_720p.h264` shows boxes on people.

---

### 3.5 Engine: where it comes from (and building it by hand)

NVIDIA ships the portable model (`.onnx`) + INT8 calibration table, **never an
`.engine`**: an engine is compiled for one GPU + TensorRT version (here Xavier
NX, TensorRT 8.5.2). On the first run `nvinfer` finds no file at
`model-engine-file`, builds from `onnx-file` + `int8-calib-file` (several
minutes, silent), and saves it under that name
(`<model>_b<batch>_gpu<id>_<precision>.engine`). Changing `batch-size` or
`network-mode` changes the name → rebuild.

To build it yourself (shows progress, lets you benchmark):

```bash
cd ~/code/retail-counter/models/peoplenet
/usr/src/tensorrt/bin/trtexec \
  --onnx=resnet34_peoplenet_int8.onnx \
  --int8 \
  --calib=resnet34_peoplenet_int8.txt \
  --minShapes=\'input_1:0\':1x3x544x960 \
  --optShapes=\'input_1:0\':1x3x544x960 \
  --maxShapes=\'input_1:0\':1x3x544x960 \
  --saveEngine=resnet34_peoplenet_int8.onnx_b1_gpu0_int8.engine
```

- `input_1:0` is the input name (first entry of the calibration table); the
  escaped quotes are needed because the name contains `:`.
- If `trtexec` complains the model is static, drop the three `--*Shapes` lines.
- `--saveEngine` must match `model-engine-file` exactly.
- Benchmark only: `trtexec --loadEngine=<file>.engine` → `Throughput: … qps`.

### 3.6 Performance

- **Power mode.** The board was in `MODE_10W_DESKTOP` (GPU capped at 510 MHz
  of 1109 MHz). For inference: `sudo nvpmodel -m 8` (20 W, 6 cores) and
  `sudo jetson_clocks` (resets on reboot). Check with `sudo nvpmodel -q`.
- **Don't `g_print` every frame** in the probe (especially over SSH): print
  every N frames or only when the count changes.
- `interval=1` in the config infers every other frame (the tracker fills gaps
  later).

---

## 4. Stage 10 (moved up) — PeopleNet → FaceDetect

Primary detector finds **people** in the whole frame; a **secondary detector**
runs only inside each person box and finds **faces**.

```
uridecodebin → nvstreammux → nvinfer (PGIE: PeopleNet, gie-unique-id=1)
             → nvinfer (SGIE: FaceDetect, gie-unique-id=2, on class 0 of GIE 1)
             → nvvideoconvert → nvdsosd → nv3dsink
```

Demo video: `media/sample-videos/face-demographics-walking.mp4` (768×432).

### 4.1 Download FaceDetect

NGC model `nvidia/tao/facenet`, version **`pruned_quantized_v2.0.1`**:
DetectNet_v2 (same output format as PeopleNet), 1 class (`face`), input
3×416×736, shipped as an **encrypted `.etlt`** (key `nvidia_tlt`) — not ONNX.

```bash
cd ~/code/retail-counter
mkdir -p models/facenet && cd models/facenet
wget --content-disposition 'https://api.ngc.nvidia.com/v2/models/nvidia/tao/facenet/versions/pruned_quantized_v2.0.1/zip' -O facenet.zip
unzip facenet.zip && rm facenet.zip
echo face > labels.txt
ls   # int8_calibration.txt  labels.txt  model.etlt
```

The calibration table header is `TRT-8001-…` (made with TensorRT 8.0), older
than the Jetson's 8.5.2 → build in **FP16** to avoid depending on it. INT8 can
be tried later (`-t int8 -c int8_calibration.txt`).

### 4.2 Engine

`trtexec` can't read `.etlt` (it's encrypted). Two options:

**A. Let `nvinfer` build it** (simplest): the config below has
`tlt-encoded-model` + `tlt-model-key`; first run builds
`model.etlt_b16_gpu0_fp16.engine`.

**B. Build it by hand with `tao-converter`** — NVIDIA's tool that decrypts the
`.etlt` and builds the engine. Use the build matching this Jetson's TensorRT
(8.5.2.2, aarch64):

```bash
mkdir -p ~/.local/bin && cd ~/.local/bin
wget -q 'https://api.ngc.nvidia.com/v2/resources/nvidia/tao/tao-converter/versions/v4.0.0_trt8.5.2.2_aarch64/files/tao-converter'
chmod +x tao-converter

cd ~/code/retail-counter/models/facenet
TRT_LIB_PATH=/usr/lib/aarch64-linux-gnu TRT_INCLUDE_PATH=/usr/include/aarch64-linux-gnu \
tao-converter \
  -k nvidia_tlt \
  -d 3,416,736 \
  -o output_cov/Sigmoid,output_bbox/BiasAdd \
  -t fp16 \
  -m 16 \
  -e model.etlt_b16_gpu0_fp16.engine \
  model.etlt
```

| Flag | Meaning |
|---|---|
| `-k nvidia_tlt` | Key to decrypt the `.etlt` (published on the model card) |
| `-d 3,416,736` | Input C,H,W |
| `-o …` | Output layer names (same two as PeopleNet, without `:0` — this is a UFF/etlt model, not ONNX) |
| `-t fp16` | Precision (`fp32`, `fp16`, `int8`) |
| `-m 16` | Max batch: a secondary runs on **every person crop** of the frame at once, so batch > 1 |
| `-e …` | Output engine; must match `model-engine-file` in the config |

If it fails loading `libcrypto`/`libssl`: `sudo apt install libssl-dev`.

### 4.3 Config: `config/sgie_facenet.txt`

```ini
[property]
gpu-id=0

# --- preprocessing ---
# 1/255
net-scale-factor=0.0039215697906911373
# 0 = RGB
model-color-format=0
infer-dims=3;416;736
# person crops are tall, the network input is wide: scale without
# stretching the face, pad the rest
maintain-aspect-ratio=1
symmetric-padding=1

# --- model files ---
tlt-encoded-model=../models/facenet/model.etlt
tlt-model-key=nvidia_tlt
uff-input-blob-name=input_1
labelfile-path=../models/facenet/labels.txt
model-engine-file=../models/facenet/model.etlt_b16_gpu0_fp16.engine

# --- how to run it ---
# up to 16 person crops per batch
batch-size=16
# 2 = FP16
network-mode=2
# 0 = detector
network-type=0
num-detected-classes=1

# --- secondary mode ---
# 2 = run on objects (crops), not on the full frame
process-mode=2
# this nvinfer's ID; faces in the metadata carry unique_component_id=2
gie-unique-id=2
# only on objects produced by the PGIE (gie-unique-id=1) ...
operate-on-gie-id=1
# ... of class 0 = person
operate-on-class-ids=0
# skip people too small to contain a usable face
input-object-min-width=40
input-object-min-height=80

# --- output parsing (DetectNet_v2, same as PeopleNet) ---
output-blob-names=output_cov/Sigmoid;output_bbox/BiasAdd
# 2 = NMS
cluster-mode=2

[class-attrs-all]
pre-cluster-threshold=0.3
nms-iou-threshold=0.4
# at most a couple of faces per person crop
topk=2
```

**PGIE change:** PeopleNet itself also outputs `bag` (1) and `face` (2). To see
only FaceDetect's faces, add under `[property]` in `pgie_peoplenet.txt`:

```ini
# keep only person (0); faces come from the secondary
filter-out-class-ids=1;2
```

Key ideas:

- `process-mode=2` + `operate-on-gie-id` + `operate-on-class-ids` is what makes
  an `nvinfer` a **secondary**: it crops each matching object, batches the
  crops, and runs on them.
- A secondary **detector** adds **new `NvDsObjectMeta`** (one per face) with
  coordinates already mapped back to the full frame, `unique_component_id=2`
  and `parent` pointing at the person. (A secondary *classifier* would instead
  add `NvDsClassifierMeta` to the person.)
- Without a tracker, the SGIE runs on every person every frame. With
  `nvtracker` (stage 3) it can skip objects it already processed.

### 4.4 Test from the command line

```bash
export DISPLAY=:1 XAUTHORITY=/run/user/1000/gdm/Xauthority
cd ~/code/retail-counter
gst-launch-1.0 \
  uridecodebin uri=file://$PWD/media/sample-videos/face-demographics-walking.mp4 ! m.sink_0 \
  nvstreammux name=m batch-size=1 width=768 height=432 ! \
  nvinfer config-file-path=config/pgie_peoplenet.txt ! \
  nvinfer config-file-path=config/sgie_facenet.txt ! \
  nvvideoconvert ! nvdsosd ! nv3dsink
```

Expected: a box on each person and a smaller box on each visible face.

### 4.5 Port it to `main.c`

1. Create a second `nvinfer` (`"secondary-nvinference-engine"`) with
   `config-file-path` = `"config/sgie_facenet.txt"`, and `nvdsosd`.
2. Link `streammux → pgie → sgie → nvvidconv → nvosd → sink`.
3. `nvstreammux` `width`/`height` = the video's size (768×432 for this one).
   Better: pass them as command-line arguments.
4. Move the probe to the **sgie src pad** (or the osd sink pad) so it sees
   both people and faces, and count by origin:

   ```c
   for (NvDsMetaList *l_obj = frame_meta->obj_meta_list; l_obj; l_obj = l_obj->next) {
     NvDsObjectMeta *obj = (NvDsObjectMeta *)l_obj->data;
     if (obj->unique_component_id == 1 && obj->class_id == 0) people++;
     else if (obj->unique_component_id == 2) faces++;   /* obj->parent = its person */
   }
   ```

**Done when:** the app shows person and face boxes on
`face-demographics-walking.mp4` and prints people/faces counts.

---

## 5. Stage 3 — Tracker (`nvtracker`)

Until now each frame is analysed on its own: the probe knows "4 people in this
frame", not whether they are the same 4 as before. The tracker gives every
object an **`object_id` that persists across frames**. Everything after this
depends on it:

- **unique people** ("37 different people passed") instead of per-frame counts
- **time in zone** (stage 5): entry and exit of the same `object_id`
- **one snapshot per person** (stage 4), not one per frame
- secondaries can work on people that already have an identity

Pipeline (tracker **between primary and secondary**):

```
uridecodebin → nvstreammux → nvinfer (PeopleNet) → nvtracker → nvinfer (FaceDetect)
             → nvvideoconvert → nvdsosd → nv3dsink
```

### 5.1 Choose an algorithm

One library (`/opt/nvidia/deepstream/deepstream/lib/libnvds_nvmultiobjecttracker.so`),
the algorithm is chosen by its YAML config. Installed in
`/opt/nvidia/deepstream/deepstream/samples/configs/deepstream-app/`:

| Config | How it matches objects between frames | Cost | Notes |
|---|---|---|---|
| `config_tracker_IOU.yml` | Box overlap with the previous frame | Lowest | Loses / swaps IDs when people cross or the detector misses a frame |
| `config_tracker_NvSORT.yml` | Overlap + motion prediction (Kalman filter) | Low | Good baseline; relies on good detections |
| `config_tracker_NvDCF_perf.yml` | + **visual appearance** (correlation filter) | Medium | Handles short occlusions and missed detections. **Start here.** |
| `config_tracker_NvDCF_accuracy.yml` | Same, more features | Higher | Crowded scenes |
| `config_tracker_NvDCF_max_perf.yml` | Same, fewer features | Lower | When GPU is tight |
| `config_tracker_NvDeepSORT.yml` | + re-identification network | Highest | Needs a ReID model; the most robust to long occlusions |

All six are copied into the project (`config/tracker/`), so the project does
not depend on the DeepStream sample folder and they can be tuned and versioned.
Use `config/tracker/config_tracker_NvDCF_perf.yml` to start.

> `config_tracker_NvDCF_accuracy.yml` and `config_tracker_NvDeepSORT.yml` use a
> **ReID network** (`mars-small128.uff`) at
> `/opt/nvidia/deepstream/deepstream/samples/models/Tracker/`, which is **not
> installed** on this Jetson. They fail until that model is downloaded into the
> project (e.g. `models/tracker/`) and their `uffFile` / `modelEngineFile` paths
> point there. IOU, NvSORT, NvDCF_perf and NvDCF_max_perf need no model.

Worth reading in it (YAML, so `#` comments are fine here):

| Key | Meaning |
|---|---|
| `BaseConfig.minDetectorConfidence` | Ignore detections below this confidence |
| `TargetManagement.probationAge` | Frames an object must be seen before it gets an ID shown (filters one-frame false detections) |
| `TargetManagement.maxShadowTrackingAge` | Frames an object is kept alive without detections (occlusions) before its ID is dropped |
| `TargetManagement.earlyTerminationAge` | Drop a new track quickly if it is not confirmed |

### 5.2 `nvtracker` properties

Unlike `nvinfer`, `nvtracker` is configured with **element properties**; the
YAML only holds the algorithm's parameters.

| Property | Value | Meaning |
|---|---|---|
| `ll-lib-file` | `/opt/nvidia/deepstream/deepstream/lib/libnvds_nvmultiobjecttracker.so` | The tracker implementation ("low-level library") |
| `ll-config-file` | `config/tracker/config_tracker_NvDCF_perf.yml` | Algorithm + parameters (relative to the current directory) |
| `tracker-width` / `tracker-height` | `640` / `384` | Resolution the tracker works at (visual features for NvDCF). Multiples of 32; lower = faster |
| `gpu-id` | `0` | |
| `display-tracking-id` | `TRUE` (default) | `nvdsosd` shows the ID next to each box |

### 5.3 Test from the command line

```bash
export DISPLAY=:1 XAUTHORITY=/run/user/1000/gdm/Xauthority
cd ~/code/retail-counter
gst-launch-1.0 \
  uridecodebin uri=file://$PWD/media/sample-videos/face-demographics-walking.mp4 ! m.sink_0 \
  nvstreammux name=m batch-size=1 width=768 height=432 ! \
  nvinfer config-file-path=config/pgie_peoplenet.txt ! \
  nvtracker ll-lib-file=/opt/nvidia/deepstream/deepstream/lib/libnvds_nvmultiobjecttracker.so \
            ll-config-file=config/tracker/config_tracker_NvDCF_perf.yml tracker-width=640 tracker-height=384 ! \
  nvinfer config-file-path=config/sgie_facenet.txt ! \
  nvvideoconvert ! nvdsosd ! nv3dsink
```

Expected: each person's label shows a number that stays the same while they
walk. Try `config/tracker/config_tracker_IOU.yml` too and compare when people cross.

### 5.4 Port it to `main.c`

1. Create `nvtracker` (`"tracker"`), set the four properties above.
2. Add it to the bin; link `streammux → pgie → tracker → sgie_face →
   nvvidconv → nvosd → sink`.
3. While there: `nvstreammux` `width`/`height` = the video's size (768×432
   for this one; it is still 1280×780). Better as command-line arguments.
4. Probe (on the sgie src pad, as now): use `obj->object_id` to count
   **unique** people.

```c
/* global: IDs seen so far */
static GHashTable *seen_people;   /* in main(): g_hash_table_new(g_direct_hash, g_direct_equal) */

/* inside the object loop */
if (obj->unique_component_id == 1 && obj->class_id == 0 &&
    obj->object_id != UNTRACKED_OBJECT_ID) {
  gpointer key = GSIZE_TO_POINTER(obj->object_id);   /* guint64 fits in a pointer on aarch64 */
  if (!g_hash_table_contains(seen_people, key)) {
    g_hash_table_add(seen_people, key);
    g_print("new person id=%" G_GUINT64_FORMAT " (total %u)\n",
            obj->object_id, g_hash_table_size(seen_people));
  }
}
```

- `UNTRACKED_OBJECT_ID` (`0xFFFFFFFFFFFFFFFF`): objects the tracker did not
  process. **Faces** will have it, because FaceDetect runs *after* the
  tracker; their person is `obj->parent` (which does have an ID).
- Print only when a new ID appears, not every frame.

**Done when:** IDs show on screen and stay stable while people walk, and the
app prints each new person once with a running total of unique people.

### 5.5 What to observe

- **ID switches:** two people crossing swap numbers → try NvDCF_accuracy, or
  raise `maxShadowTrackingAge`.
- **One person, several IDs over time** (lost then re-found) → the unique
  count is too high. Compare IOU vs NvDCF on the same video.
- These errors are why counts from a tracker are approximate; zones and
  entry/exit lines (stage 5) reduce their impact.

---

## 6. Stage 6 — Two sources + tiler

Run the current pipeline (PeopleNet → tracker → FaceDetect) on **two videos at
once**, shown side by side in one window, with counts **per source**. This is
the base of the two-source YoloV5 task; the models are swapped later.

```
uridecodebin (src 0) ─┐
                      ├─► nvstreammux ─► PeopleNet ─► nvtracker ─► FaceDetect
uridecodebin (src 1) ─┘   (batch 2)
          ─► nvmultistreamtiler ─► nvvideoconvert ─► nvdsosd ─► nv3dsink
             (1 row × 2 columns)
```

Test videos (both 768×432, so the muxer stretches neither):
`media/sample-videos/face-demographics-walking.mp4` and
`media/sample-videos/people-detection.mp4`.

### 6.1 Concepts

- **Batching.** `nvstreammux` takes one frame from each source and makes a
  batch of N. Each model runs **once per batch** on the GPU, not once per
  camera — the reason to use DeepStream for several cameras.
- **`source_id`.** Frames stay separate inside the batch: each
  `NvDsFrameMeta` has `source_id` (0, 1, …) = the muxer pad (`sink_0`,
  `sink_1`) it came in on. Counts must be kept per source.
- **Tracker** handles several streams by itself; IDs are tracked per stream.
- **`nvmultistreamtiler`** composes the N frames of a batch into **one** image
  (a grid) for display. Everything that needs per-source metadata (probes)
  goes **before** it. The alternative, `nvstreamdemux`, splits the batch back
  into N separate streams (one sink per camera); not needed here.
- **End of stream.** With files of different lengths, the muxer keeps going
  until **all** sources have ended.

### 6.2 Config changes

**`pgie_peoplenet.txt`** — the primary now gets batches of 2:

```ini
# must match nvstreammux batch-size
batch-size=2
model-engine-file=../models/peoplenet/resnet34_peoplenet_int8.onnx_b2_gpu0_int8.engine
```

The engine name changes (`_b2_`), so a new engine is built on the first run
(or by hand: §3.5's `trtexec` command with `2x3x544x960` in the three
`--*Shapes` and `_b2_` in `--saveEngine`). If the ONNX turns out to have a
fixed batch of 1 and the build fails, keep `batch-size=1` in the config:
`nvinfer` then runs the model twice per batch — slower, but correct.

**`sgie_facenet.txt`** — no change (`batch-size=16` already holds the person
crops of both frames).

**Tracker** — no change.

### 6.3 Test from the command line

```bash
export DISPLAY=:1 XAUTHORITY=/run/user/1000/gdm/Xauthority
cd ~/code/retail-counter
V=$PWD/media/sample-videos
gst-launch-1.0 \
  uridecodebin uri=file://$V/face-demographics-walking.mp4 ! m.sink_0 \
  uridecodebin uri=file://$V/people-detection.mp4 ! m.sink_1 \
  nvstreammux name=m batch-size=2 width=768 height=432 ! \
  nvinfer config-file-path=config/pgie_peoplenet.txt ! \
  nvtracker ll-lib-file=/opt/nvidia/deepstream/deepstream/lib/libnvds_nvmultiobjecttracker.so \
            ll-config-file=config/tracker/config_tracker_NvDCF_perf.yml tracker-width=640 tracker-height=384 ! \
  nvinfer config-file-path=config/sgie_facenet.txt ! \
  nvmultistreamtiler rows=1 columns=2 width=1536 height=432 ! \
  nvvideoconvert ! nvdsosd ! nv3dsink
```

Expected: both videos side by side, person and face boxes with IDs in each.

### 6.4 Port it to `main.c`

**1. Sources from the command line.** Usage becomes
`./retail-counter <uri-or-file> [<uri-or-file> ...]`, so `N = argc - 1`.
Create one `uridecodebin` per argument, each with a unique name
(`"source-0"`, `"source-1"`, …).

**2. Each source links to its own muxer pad.** `cb_newpad` currently
hardcodes `"sink_0"`. Store the index on each `uridecodebin` and read it back
in the callback:

```c
/* when creating source i */
g_object_set_data(G_OBJECT(source), "source-index", GUINT_TO_POINTER(i));
g_signal_connect(source, "pad-added", G_CALLBACK(cb_newpad), streammux);

/* in cb_newpad */
guint idx = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(decodebin), "source-index"));
gchar pad_name[16];
g_snprintf(pad_name, sizeof(pad_name), "sink_%u", idx);
GstPad *sinkpad = gst_element_get_request_pad(streammux, pad_name);
```

(`GUINT_TO_POINTER` is fine here: a source index is small, unlike
`object_id`.)

**3. Muxer:** `batch-size` = N.

**4. Tiler:** create `nvmultistreamtiler`, place it after the secondary.

```c
guint rows = (guint)sqrt((double)N);          /* 2 sources -> 1 row */
guint cols = (N + rows - 1) / rows;           /*            -> 2 columns */
g_object_set(G_OBJECT(tiler), "rows", rows, "columns", cols,
             "width", width * cols, "height", height * rows, NULL);
```

Link: `streammux → pgie → tracker → sgie → tiler → nvvidconv → nvosd → sink`.
`sqrt` needs `#include <math.h>` and `-lm` in the Makefile's `LIBS`.

**5. Probe:** keep it on the **sgie src pad** (before the tiler). Count per
`frame_meta->source_id`, with one set of seen IDs per source:

```c
#define MAX_SOURCES 8
static GHashTable *seen_people[MAX_SOURCES];  /* in main(): one g_hash_table_new(...) per source */

/* in the frame loop */
guint src = frame_meta->source_id;
/* in the object loop, for tracked people */
GHashTable *seen = seen_people[src];
if (!g_hash_table_contains(seen, key)) {
  g_hash_table_add(seen, key);
  g_print("source %u: new person id=%" G_GUINT64_FORMAT " (total %u)\n",
          src, obj->object_id, g_hash_table_size(seen));
}
```

Check `N <= MAX_SOURCES` in `main()` and exit with a message otherwise.

### 6.5 RTSP input

`uridecodebin` accepts `rtsp://…` like a file URI, but live sources need a few
changes (`live-source`, sink sync, latency, Ctrl+C). That work moved to
stage 7 (§7), together with RTSP output and recording; stage 6 is finished
with two files.

**Done when:** `./retail-counter <video1> <video2>` shows both videos side by
side with boxes and IDs, and prints new people per source with each source's
own unique total.

### 6.6 What to observe

- **FPS** with 2 sources vs 1 (`batch-size=2` should cost much less than 2×).
- **IDs** in each half of the window are independent.
- Run it with 3 or 4 sources (the same videos again) to check the tiler
  layout and the per-source counts.

---

## 7. Stage 7 — RTSP: simulated cameras, reading and writing

Real cameras send their video over the network with RTSP. This stage makes the
app work with that: first a **simulated camera** to test against, then
**reading** RTSP in `main.c`, then **writing** the result out (an MP4 file or
an RTSP stream of our own).

```
PC (simulated cameras)                  Jetson (retail-counter)
ffmpeg ─► MediaMTX :8554/cam1 ─┐
ffmpeg ─► MediaMTX :8554/cam2 ─┴─RTSP─► uridecodebin ×2 ─► nvstreammux ─► … ─► nvdsosd
                                                                    ─► display | MP4 file | RTSP :8554/ds
```

### 7.1 Concepts

**RTSP is the remote control, not the video.** Three protocols work together:

| Part | Job | Transport |
|---|---|---|
| **RTSP** | Control commands: DESCRIBE, SETUP, PLAY, TEARDOWN (text, HTTP-like) | TCP, port 554 or 8554 |
| **SDP** | Stream description in the DESCRIBE reply: codec, resolution, clock | inside RTSP |
| **RTP** + RTCP | The video, in small numbered, timestamped packets; RTCP carries timing and loss reports | UDP (or TCP, interleaved) |

**What `uridecodebin` builds inside.** It picks the chain from the URI scheme;
both end in a decoded video pad that `cb_newpad` links to `nvstreammux`, so
nothing after the muxer changes:

```
file://  filesrc ─► qtdemux ─► h264parse ─► nvv4l2decoder
rtsp://  rtspsrc ─► rtpjitterbuffer ─► rtph265depay ─► h265parse ─► nvv4l2decoder
```

`rtpjitterbuffer` holds packets for `latency` ms (2000 by default) to put them
back in order and even out network jitter.

**File vs. live camera:**

| | File | RTSP (live) |
|---|---|---|
| Pace | As fast as the pipeline goes (or file rate if the sink syncs) | Set by the camera; the pipeline must keep up or frames are dropped |
| Data | Every byte present | UDP can lose or reorder packets (grey blocks until the next keyframe) |
| Start | Instant | Handshake + jitter buffer: 1–2 s |
| End | EOS | Never: runs until stopped or the connection drops |
| Errors | Usually a bug | Normal (camera reboot, network); should reconnect |
| Seeking | Yes | No |

**Who sets the frame rate.** The camera (server) decides fps, resolution,
codec and keyframe interval; the client receives what is sent. The client can
only process *less*: `nvv4l2decoder drop-frame-interval=N` keeps every Nth
frame, `nvinfer interval=N` skips inference on N frames (the tracker fills in
the boxes).

### 7.2 Simulated cameras on the PC — **done**

[MediaMTX](https://github.com/bluenviron/mediamtx) (an RTSP server) runs in
Docker on the PC; inside it, ffmpeg reads a video file in real time and
publishes it. Each path is one camera: **H.265, 1280×720, 15 fps, no audio,
looping forever**. Running it on the PC (not the Jetson) means the stream goes
over the real network, like a camera's.

Files live in `~/rtsp-sim` on the PC, outside the repo (the videos are not
committed):

```
~/rtsp-sim/
├── mediamtx.yml     the two cameras
├── run.sh           starts the server in the foreground (Ctrl+C to stop)
└── videos/          people-detection.mp4, store-aisle-detection.mp4 (scp'd from the Jetson)
```

`mediamtx.yml`:

```yaml
paths:
  cam1:
    runOnInit: >-
      ffmpeg -hide_banner -loglevel warning -re -stream_loop -1
      -i /videos/people-detection.mp4
      -vf fps=15,scale=1280:720 -c:v libx265 -preset ultrafast -tune zerolatency
      -g 15 -pix_fmt yuv420p -an
      -f rtsp rtsp://localhost:$RTSP_PORT/$MTX_PATH
    runOnInitRestart: yes
  cam2:   # same, with /videos/store-aisle-detection.mp4
```

| ffmpeg flag | Why |
|---|---|
| `-re` | Read at the file's real speed: this is what makes it "live" |
| `-stream_loop -1` | Loop forever; timestamps keep increasing, so the app sees one endless stream |
| `-vf fps=15,scale=1280:720` | 15 fps, 720p, like a typical analytics camera (the sources are 12 fps 768×432 and 59.94 fps 720×404) |
| `-c:v libx265 -preset ultrafast` | H.265 on the PC's CPU (~6 % per stream) |
| `-tune zerolatency` | No B-frames or lookahead: frames leave as soon as they are encoded |
| `-g 15` | A keyframe every second: quick start for a new client, quick recovery after loss |
| `-an` | Drop the AAC audio (the app ignores it anyway) |

`runOnInitRestart: yes` restarts ffmpeg if it ever exits.

Start and stop:

```bash
~/rtsp-sim/run.sh               # foreground, or:
docker run -d --rm --name rtsp-sim --network host \
  -v ~/rtsp-sim/mediamtx.yml:/mediamtx.yml:ro -v ~/rtsp-sim/videos:/videos:ro \
  bluenviron/mediamtx:latest-ffmpeg
docker stop rtsp-sim
```

Streams: `rtsp://192.168.1.126:8554/cam1` and `/cam2` (the PC's wired
address). Check from the Jetson:

```bash
gst-launch-1.0 -v uridecodebin uri=rtsp://192.168.1.126:8554/cam1 ! nvvideoconvert ! \
  fpsdisplaysink video-sink=fakesink text-overlay=false
```

Verified: caps `video/x-h265 … width=1280, height=720, framerate=15/1` and an
average of ~15 fps on both cameras.

### 7.3 Reading: RTSP input in `main.c` — **done**

Reading already works without changes: `main.c` passes a valid URI through
untouched, and `uridecodebin` handles `rtsp://`. Run it as it is first, to
compare before and after:

```bash
./retail-counter rtsp://192.168.1.126:8554/cam1 rtsp://192.168.1.126:8554/cam2
```

Then the changes:

**1. `live-source` from the URIs** (now hardcoded to 0). Also set
`batched-push-timeout` to one frame interval (NVIDIA's recommendation: 1/fps;
66 ms at 15 fps). The current 40 ms is shorter than the gap between camera
frames, so batches would often go out with only one camera's frame.

```c
gboolean live = FALSE;
for (guint i = 0; i < num_sources; i++)
  if (g_str_has_prefix(uris[i], "rtsp://"))
    live = TRUE;

g_object_set(G_OBJECT(streammux), ..., "live-source", live,
             "batched-push-timeout", live ? 66666 : 40000, NULL);
```

**2. `sync=FALSE` on the display sink when live.** A syncing sink holds each
frame until its timestamp is due; live frames already arrive late (network +
jitter buffer), so they are shown late or dropped as "too late".

```c
if (live)
  g_object_set(G_OBJECT(sink), "sync", FALSE, NULL);
```

**3. Lower the RTSP latency** (2000 ms by default). `uridecodebin` emits
`source-setup` with the source element it created; only `rtspsrc` has a
`latency` property, so files are skipped:

```c
static void cb_source_setup(GstElement *bin, GstElement *source, gpointer data) {
  if (g_object_class_find_property(G_OBJECT_GET_CLASS(source), "latency"))
    g_object_set(G_OBJECT(source), "latency", 200, NULL);   /* ms */
}

/* next to the pad-added connect, for each source */
g_signal_connect(G_OBJECT(src), "source-setup", G_CALLBACK(cb_source_setup), NULL);
```

**4. Stop cleanly with Ctrl+C.** A live stream never sends EOS, and Ctrl+C
kills the process without cleanup. Catch SIGINT and send EOS to the pipeline;
`bus_call` then quits as it does at the end of a file. Print each source's
final total after the loop. (Stage 7.4's MP4 output depends on this.)

```c
#include <glib-unix.h>

static gboolean on_sigint(gpointer data) {
  g_print("\nCtrl+C: stopping\n");
  gst_element_send_event(GST_ELEMENT(data), gst_event_new_eos());
  return G_SOURCE_REMOVE;
}

/* before g_main_loop_run */
g_unix_signal_add(SIGINT, on_sigint, pipeline);
```

**5. Cosmetic:** `Playing URI: argv[1]` prints only the first source.

**Later — reconnecting.** `bus_call` quits on any error, so if one camera
drops, both stop (try it: `docker stop rtsp-sim` while the app runs). The fix
is DeepStream's `nvurisrcbin` instead of `uridecodebin`, with
`rtsp-reconnect-interval`.

**Done when:** the app runs on both simulated cameras with boxes ~0.2 s behind
real time, runs past the end of the clips without stopping, and Ctrl+C prints
the per-source totals and exits without errors. Running it with two files
still works as in §6.

### 7.4 Writing: save to file / stream out over RTSP

_Later, and mainly as a debugging tool._ Recording everything fills the disk
(~0.5–0.9 GB per camera per hour at 720p H.265, against ~32 GB free) and is
an NVR's job, not this app's. Event evidence comes first: thumbnails (§8),
then event clips (§9).

After `nvdsosd`, the frames (with boxes drawn) are encoded to H.265 with the
Jetson's hardware encoder and either saved or served:

```
nvdsosd ─► nvvideoconvert ─► nvv4l2h265enc ─┬─► h265parse ─► qtmux ─► filesink out.mp4
                                            └─► rtph265pay ─► udpsink 127.0.0.1:5400
                                                     ▲ read by the app's RTSP server ─► rtsp://<jetson>:8554/ds
```

**Test the file branch from the command line first.** `-e` makes Ctrl+C send
EOS, which `qtmux` needs to write the MP4 index; without it the file does not
play.

```bash
gst-launch-1.0 -e uridecodebin uri=rtsp://192.168.1.126:8554/cam1 ! m.sink_0 \
  nvstreammux name=m batch-size=1 width=1280 height=720 live-source=1 ! \
  nvinfer config-file-path=config/pgie_peoplenet_b4.txt ! nvvideoconvert ! nvdsosd ! \
  nvvideoconvert ! nvv4l2h265enc bitrate=4000000 ! h265parse ! qtmux ! filesink location=/tmp/out.mp4
```

**In `main.c`: an output bin.** Keep the choice of output in one function in a
new `src/output.c` that returns a `GstBin` with one ghost `sink` pad, so
`main.c` links `nvosd → output` the same way for every mode:

```c
/* output.h */
typedef enum { OUT_DISPLAY, OUT_FILE, OUT_RTSP } OutputMode;
GstElement *output_bin_new(OutputMode mode, const gchar *arg);   /* arg: file path */

/* output.c, end of output_bin_new: expose the first element's sink pad */
GstPad *target = gst_element_get_static_pad(first, "sink");
gst_element_add_pad(bin, gst_ghost_pad_new("sink", target));
gst_object_unref(target);
```

- **Display:** the current `nv3dsink` moves in here.
- **File:** `nvvideoconvert ! nvv4l2h265enc ! h265parse ! qtmux ! filesink`.
- **RTSP:** `nvvideoconvert ! nvv4l2h265enc insert-sps-pps=1 iframeinterval=15
  ! rtph265pay ! udpsink host=127.0.0.1 port=5400 sync=0 async=0`, plus a
  `GstRTSPServer` that re-serves that UDP stream:

```c
GstRTSPServer *server = gst_rtsp_server_new();
g_object_set(server, "service", "8554", NULL);
GstRTSPMediaFactory *factory = gst_rtsp_media_factory_new();
gst_rtsp_media_factory_set_launch(factory,
    "( udpsrc name=pay0 port=5400 caps=\"application/x-rtp, media=video, "
    "clock-rate=90000, encoding-name=H265, payload=96\" )");
gst_rtsp_media_factory_set_shared(factory, TRUE);
gst_rtsp_mount_points_add_factory(gst_rtsp_server_get_mount_points(server), "/ds", factory);
gst_rtsp_server_attach(server, NULL);   /* runs in the app's GMainLoop */
```

- **Command line:** a `--out display|file:<path>|rtsp` option, display by default.
- **Makefile:** add `gstreamer-rtsp-server-1.0` to both `pkg-config` lines
  (`main.c` already includes the header, but the library is not linked yet).

`insert-sps-pps=1` repeats the codec headers before every keyframe, so a client
that connects mid-stream can start decoding.

**Done when:** `--out file:/tmp/out.mp4` + Ctrl+C gives an MP4 that plays on
the PC with boxes drawn; `--out rtsp` can be watched in VLC on the PC at
`rtsp://192.168.1.239:8554/ds` while the app reads the two simulated cameras.

### 7.5 What to observe

- **Delay:** time from starting the app to the first frame, and how far the
  boxes lag the video, with `latency` 2000 vs 200.
- **Loop point:** the tracker gives the same people new IDs when a clip
  restarts, so unique totals keep growing.
- **Camera loss:** `docker stop rtsp-sim` while running; the app gets an
  error, not EOS.
- **End-to-end delay of the output:** VLC adds its own buffer (~1 s by
  default; lower it with `--network-caching=200`).
- **Encoder load:** `tegrastats` shows the hardware encoder (`NVENC`) busy
  while the GPU load stays the same.

---

## 8. Stage 4 — Thumbnails of new people (`nvds_obj_encode`) — **done**

When the tracker gives a person a new ID, save a JPEG of that person's box:
`thumbs/src0_id17.jpg`. The trigger is the "new person" event the probe already
prints. This is the first piece of event evidence; event clips (§9) come next,
with the same `object_id` in their names to link the two.

### 8.1 Concepts

- **A library, not an element.** The encoder (`libnvds_batch_jpegenc`,
  header `nvds_obj_encode.h`) is called from our own probe, on the FaceDetect
  `src` pad. That is before the tiler and before `nvdsosd`, so each crop comes
  from its camera's own frame, with no boxes drawn on it. The JPEG encoding
  runs on the Jetson's hardware JPEG engine, not the CPU.
- **`NvDsObjEncUsrArgs` is not metadata.** It is a plain struct of
  *arguments* ("user args") for one encode: what to do with the result
  (`saveImg`, `attachUsrMeta`), file name, quality, scaling, crop or whole
  frame (`isFrame`). Filling it in does nothing by itself.
- **Who writes the file.** `nvds_obj_enc_process()` only *queues* the job and
  returns at once (non-blocking). `nvds_obj_enc_finish()` waits for all
  queued jobs; the library then writes each JPEG to `fileNameImg`, relative to
  the directory the app runs from. With an empty `fileNameImg` it invents
  `frame_stream_object_TYPE_WxH.jpg`.
- **`saveImg` vs `attachUsrMeta`.** `saveImg` writes a file.
  `attachUsrMeta` attaches the JPEG bytes to the object's
  `obj_user_meta_list` (type `NVDS_CROP_IMAGE_META`) for a later probe to read,
  e.g. to send them over the network. For files only, `saveImg` is enough.
- **The frame's pixels.** The probe sees a `GstBuffer`; mapping it gives an
  `NvBufSurface *`, the batch of frames in GPU memory, which is what the
  encoder crops from.
- **`snprintf`** builds the file name into the fixed-size
  `fileNameImg[FILE_NAME_SIZE]` array without overflowing it.

### 8.2 Header and Makefile

`nvds_obj_encode.h` uses `NvBufSurface` without including its header, so
include `nvbufsurface.h` first (and `stdio.h` for `snprintf`):

```c
#include "nvbufsurface.h"
#include "nvds_obj_encode.h"
#include <stdio.h>
```

Link the library, in the `Makefile`:

```make
LIBS += -L$(NVDS_LIB) -lnvdsgst_meta -lnvds_meta -lnvds_yml_parser -lnvds_batch_jpegenc
```

**On this board: the JPEG library mismatch (fixed in the Makefile).** The
first run crashed:

```
JPEG parameter struct mismatch: library thinks size is 720, caller expects 728
Segmentation fault (core dumped)
```

`nvds_obj_enc` passes the encoding to NVIDIA's `libnvjpeg.so`, which belongs
to L4T, not DeepStream. DeepStream 6.2 was built for L4T R35.2.1 (JetPack
5.1); this board has R35.3.1 (JetPack 5.1.1), whose `libnvjpeg` uses a
720-byte `jpeg_compress_struct` (checked by compiling against
`/usr/src/jetson_multimedia_api/include/libjpeg-8b`), while DeepStream's
encoder was compiled expecting 728. The library refuses the call and the
error handling crashes.

The proper fix is JetPack 5.1.2 + DeepStream 6.3 (a matched pair). Instead,
the `Makefile` does this automatically, only for DeepStream 6.2 on an L4T
other than R35.2.1:

1. Downloads R35.2.1's `nvidia-l4t-multimedia` package from NVIDIA's apt
   server and copies only `libnvjpeg.so` to `third_party/l4t-35.2.1/`
   (gitignored: NVIDIA licence). Nothing is installed.
2. Links the app with `-rpath '$ORIGIN/third_party/l4t-35.2.1'` as a
   `DT_RPATH` (`--disable-new-dtags`), so it is searched before the system's
   `tegra/libnvjpeg.so`, also for the library DeepStream's encoder loads with
   `dlopen`, and from any working directory.

Check: `readelf -d retail-counter | grep RPATH` lists the folder, and
`LD_DEBUG=files ./retail-counter … 2>&1 | grep libnvjpeg` shows it loaded
from `third_party/`. On any other machine (another L4T, DeepStream 6.3+, x86)
the Makefile skips all of this.

### 8.3 Encoder context in `main()`

Create one context for the whole run, pass it to the probe as `data`, and
create the output directory (the encoder does not):

```c
NvDsObjEncCtxHandle enc_ctx = nvds_obj_enc_create_context(0);   /* GPU 0 */
if (!enc_ctx) {
  g_printerr("Could not create the JPEG encoder context.\n");
  return -1;
}
g_mkdir_with_parents("thumbs", 0755);

gst_pad_add_probe(inf_pad, GST_PAD_PROBE_TYPE_BUFFER,
                  pgie_src_pad_buffer_probe, enc_ctx, NULL);   /* was NULL */
```

After the main loop, once the pipeline is in `GST_STATE_NULL`:

```c
nvds_obj_enc_destroy_context(enc_ctx);
```

### 8.4 The probe

Map the buffer once per batch, queue one encode per new person, finish once
per batch, unmap:

```c
static GstPadProbeReturn
pgie_src_pad_buffer_probe(GstPad *pad, GstPadProbeInfo *info, gpointer data) {
  NvDsObjEncCtxHandle enc_ctx = (NvDsObjEncCtxHandle)data;
  GstBuffer *buf = (GstBuffer *)info->data;
  NvDsBatchMeta *batch_meta = gst_buffer_get_nvds_batch_meta(buf);

  GstMapInfo inmap = GST_MAP_INFO_INIT;
  if (!gst_buffer_map(buf, &inmap, GST_MAP_READ))
    return GST_PAD_PROBE_OK;
  NvBufSurface *surface = (NvBufSurface *)inmap.data;
  gboolean queued = FALSE;

  /* ... frame and object loops as now; for a new tracked person: */
          NvDsObjEncUsrArgs user_data = {0};
          user_data.saveImg = TRUE;
          user_data.quality = 85;
          snprintf(user_data.fileNameImg, sizeof(user_data.fileNameImg),
                   "thumbs/src%u_id%" G_GUINT64_FORMAT ".jpg", src,
                   obj->object_id);
          nvds_obj_enc_process(enc_ctx, &user_data, surface, obj, frame_meta);
          queued = TRUE;
  /* ... end of loops */

  if (queued)
    nvds_obj_enc_finish(enc_ctx);   /* the JPEGs are written here */
  gst_buffer_unmap(buf, &inmap);
  return GST_PAD_PROBE_OK;
}
```

### 8.5 Test

```bash
cd ~/code/retail-counter && make && rm -rf thumbs
./retail-counter rtsp://192.168.1.126:8554/cam1 rtsp://192.168.1.126:8554/cam2
# Ctrl+C after a while, then
ls thumbs | head; ls thumbs | wc -l
```

Copy a few to the PC to look at them:
`scp 'fausto@192.168.1.239:code/retail-counter/thumbs/*.jpg' /tmp/`.

**Done when:** each `new person id=N` line on the console has a matching
`thumbs/srcS_idN.jpg` showing that person, and the run's frame rate is the
same as without thumbnails.

### 8.6 What to observe

- **Duplicate people.** Two thumbnails of the same person = the tracker lost
  them and gave a new ID; the thumbnails make tracker errors visible.
- **Bad first crops.** A new ID often appears when the person is entering at
  the frame edge, half visible or tiny. Improvement: keep a second set,
  `saved[src]`, and save an ID's thumbnail the first time its box is big
  enough (e.g. height ≥ 100 px, confidence ≥ 0.5), instead of on its first
  frame.
- **Looping test clips.** Every loop of the simulated cameras brings new IDs,
  so new thumbnails; `rm -rf thumbs` between runs.
- **`.gitignore`:** add `thumbs/` so the images are never committed.

---

## 9. Event clips with Smart Record — **done**

For each new person on an RTSP camera, save a short MP4 of what happened
around them: a few seconds **before** they appeared and a few **after**,
named like the thumbnail: `clips/src0_id17.mp4` next to
`thumbs/src0_id17.jpg`.

### 9.1 Concepts

**Smart Record** is built into `nvurisrcbin`, DeepStream's replacement for
`uridecodebin`. Inside the bin, the camera's **encoded** stream is split
before the decoder: one branch is decoded for the pipeline as before, the
other goes into a rolling **cache** of the last N seconds of H.265.

```
nvurisrcbin (RTSP)
  rtspsrc ─► depay ─► parse ─► tee ─► decoder ─► vsrc_0 pad ─► nvstreammux ─► …
                                └──► cache (last 10 s of H.265) ─► [start-sr] ─► mp4 ─► clips/
```

- **No re-encoding:** the clip is the camera's own H.265 copied into an MP4,
  so it costs almost nothing. The flip side: it is recorded **before**
  inference, so it has **no boxes** drawn on it.
- **Triggered from our code:** the "new person" decision is in the probe, so
  the probe asks the source bin to record by emitting the `start-sr` action
  signal (a signal you *call*, like a method):
  `start-sr(&session_id, seconds_before, seconds_after, user_data)`.
- **`sr-done`** is emitted when the MP4 has been written and closed. It
  carries an `NvDsSRRecordingInfo` (file name, folder, duration in ms, size)
  and the same `user_data` given to `start-sr`: we pass the person's
  `object_id` through it.
- **One clip at a time per source.** A `start-sr` while that source is
  already recording is ignored without an error; check the read-only
  property `smart-rec-status` first. A person who appears during a recording
  is in that clip anyway.
- **RTSP only.** Smart Record needs `type=rtsp`. From this stage on the app
  takes **only `rtsp://` sources** (cameras, or the simulator of §7.2 for
  testing); local files are no longer accepted.

Measured on this board against the simulated camera (§7.2): `start-sr` with
3 s before + 4 s after gave a 6.7 s, 1280×720 H.265 MP4 of ~250 KB; the start
snaps to a keyframe (one per second in the simulator), so lengths are
approximate. Generated file name: `<prefix>_<source-id>_<session>_<date-time>_<n>.mp4`.

### 9.2 Replace `uridecodebin` with `nvurisrcbin`

**Accept only RTSP.** In the argument loop, reject anything else instead of
converting file paths to `file://` URIs:

```c
if (!g_str_has_prefix(argv[i + 1], "rtsp://")) {
  g_printerr("Not an RTSP URI: %s (only rtsp:// sources are supported)\n", argv[i + 1]);
  return -1;   /* free the uris[] already copied first */
}
uris[i] = g_strdup(argv[i + 1]);
```

With every source live, the `live` check from §7.3 can go: set
`live-source=1`, `batched-push-timeout=66666` and the sink's `sync=FALSE`
unconditionally, and print just `Playing N source(s)`.

Keep each source element in an array (the probe needs it to emit
`start-sr`), and configure every source for RTSP and Smart Record:

```c
static GstElement *sources[MAX_SOURCES];

/* in the source loop */
GstElement *src = gst_element_factory_make("nvurisrcbin", name);
g_object_set(G_OBJECT(src),
             "uri", uris[i],
             "source-id", (gint)i,
             "type", 2,                      /* rtsp: required for Smart Record */
             "latency", 200,                 /* ms, replaces cb_source_setup */
             "rtsp-reconnect-interval", 10,  /* s without data -> reconnect */
             "smart-record", 2,              /* 2 = local events (our probe) */
             "smart-rec-dir-path", "clips",
             "smart-rec-file-prefix", name,  /* "source-0", ... */
             "smart-rec-cache", 10,          /* s kept before the trigger */
             "smart-rec-mode", 1,            /* video only */
             "smart-rec-default-duration", 20, NULL);
g_signal_connect(G_OBJECT(src), "sr-done", G_CALLBACK(cb_sr_done), NULL);
sources[i] = src;
```

- **Remove `cb_source_setup`** and its `source-setup` connect:
  `nvurisrcbin` has no such signal; `latency` is a property of the bin.
  `rtsp-reconnect-interval` is the reconnect from §7.3's "Later".
- **Fix `cb_newpad`.** `nvurisrcbin` adds its `vsrc_0` pad **before** caps
  are set, so `gst_pad_get_current_caps()` returns `NULL` and
  `gst_caps_get_structure(NULL, 0)` crashes. Query the pad's possible caps
  instead:

  ```c
  GstCaps *caps = gst_pad_query_caps(decoder_src_pad, NULL);
  ```

- `g_mkdir_with_parents("clips", 0775);` next to the `thumbs` one.
- `.gitignore`: `clips/`.

### 9.3 Trigger from the probe

```c
#include "gst-nvdssr.h"
#define CLIP_BEFORE_S 5
#define CLIP_AFTER_S 10

/* for a new tracked person, after queuing the thumbnail */
gboolean busy = FALSE;
g_object_get(G_OBJECT(sources[src]), "smart-rec-status", &busy, NULL);
if (busy) {
  g_print("source %u: id %" G_GUINT64_FORMAT " is in the clip being recorded\n",
          src, obj->object_id);
} else {
  NvDsSRSessionId session = 0;
  g_signal_emit_by_name(sources[src], "start-sr", &session, CLIP_BEFORE_S,
                        CLIP_AFTER_S, GSIZE_TO_POINTER(obj->object_id));
}
```

`GSIZE_TO_POINTER` packs the 64-bit `object_id` into the `gpointer`, the same
trick as the hash table keys.

### 9.4 Rename in `sr-done`

The file name cannot be chosen when recording starts, so rename it when it is
done. The signal's first two arguments are the recording info and our
`user_data`; the source index comes from the bin (`"source-index"`, set in
§6.4):

```c
#include <glib/gstdio.h>   /* g_rename */

static void cb_sr_done(GstElement *bin, gpointer info_ptr, gpointer user_data,
                       gpointer data) {
  NvDsSRRecordingInfo *info = (NvDsSRRecordingInfo *)info_ptr;
  guint src = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(bin), "source-index"));
  guint64 id = GPOINTER_TO_SIZE(user_data);

  gchar *from = g_build_filename(info->dirpath, info->filename, NULL);
  gchar *to = g_strdup_printf("clips/src%u_id%" G_GUINT64_FORMAT ".mp4", src, id);
  if (g_rename(from, to) == 0)
    g_print("clip saved: %s (%.1f s)\n", to, info->duration / 1000.0);
  else
    g_printerr("clip saved as %s (rename failed)\n", from);
  g_free(from);
  g_free(to);
}
```

No Makefile change: Smart Record lives inside the `nvurisrcbin` plugin, and
`gst-nvdssr.h` only provides the types.

### 9.5 Test

```bash
cd ~/code/retail-counter && make && rm -rf thumbs clips
./retail-counter rtsp://192.168.1.126:8554/cam1 rtsp://192.168.1.126:8554/cam2
# wait for a few "clip saved" lines, Ctrl+C
ls -la clips thumbs
gst-discoverer-1.0 clips/src0_id0.mp4 | grep -E "Duration|codec"
```

Copy one to the PC and play it:
`scp 'fausto@192.168.1.239:code/retail-counter/clips/*.mp4' /tmp/`.

**Done when:** every `clip saved: clips/srcS_idN.mp4` has a matching
`thumbs/srcS_idN.jpg`; the clip (~15 s) shows the person arriving; people
appearing during a recording print "is in the clip being recorded"; a file
path as input is rejected with a clear message.

### 9.6 What to observe

- **Busy skips.** With people arriving every few seconds, most IDs fall into
  an ongoing clip. That is fine for evidence; to know which clip holds an ID,
  log `id -> current clip` when skipping.
- **Ctrl+C during a recording.** EOS should close the clip; check whether the
  last one plays.
- **Size.** ~40 KB/s at the simulator's bitrate: a 15 s clip is ~0.6 MB.
- **Reconnect.** `docker stop rtsp-sim`, wait, start it again: with
  `rtsp-reconnect-interval` the app should keep running and resume.

---

## 10. Stage 10b — YOLOv5 as the primary — **done**

Replace PeopleNet with **YOLOv5s** as the primary detector. The rest stays:
YOLOv5 → tracker → FaceDetect on the person boxes, two RTSP cameras, clips.

```
nvurisrcbin ×2 ─► nvstreammux ─► nvinfer (YOLOv5s + custom parser) ─► nvtracker ─► nvinfer (FaceDetect) ─► …
```

### 10.1 Concepts

- **80 classes instead of 3.** YOLOv5s is trained on COCO: `person` is
  class 0 (as in PeopleNet), then bicycle, car, …, toothbrush
  (`models/yolov5/labels.txt`). Anything that is not a person has to be
  filtered out, or the tracker, the OSD, the counts and the clips all pick
  up chairs and cars.
- **Why a custom parser.** `nvinfer` only knows how to turn a few network
  output formats into boxes (DetectNet_v2 like PeopleNet, SSD, …). YOLO's
  output is different, so `nvinfer` loads a function from a shared library
  you give it: `custom-lib-path` (the `.so`) + `parse-bbox-func-name` (the
  function in it). The function receives the raw output tensor and fills a
  list of `NvDsInferObjectDetectionInfo` (class, confidence, box); `nvinfer`
  then clusters them and attaches them as the `NvDsObjectMeta` the probe
  reads. This is the same idea as stage 9 (raw tensors), done by a library.
- **The output tensor.** DeepStream-Yolo's export appends a small layer to
  the model, so the ONNX output is already decoded: `batch × 25200 × 6` =
  for each of 25,200 candidate boxes, `x1 y1 x2 y2 score class`. The parser
  only drops low scores and scales boxes back to the frame.
- **A custom engine builder** (`engine-create-func-name`): the same library
  also builds the TensorRT engine itself (with the dynamic batch handled),
  instead of `nvinfer`'s default builder.
- **Letterboxing.** YOLOv5 was trained on images resized **without
  stretching**, padded with grey bars to 640×640. `maintain-aspect-ratio=1`
  + `symmetric-padding=1` make `nvinfer` do the same (PeopleNet used
  stretching: `maintain-aspect-ratio=0`).
- **Input scaling:** 640×640 RGB, pixels 0–255 → 0–1, like PeopleNet
  (`net-scale-factor` = 1/255).

### 10.2 Model and parser — **done**

Both are untracked (gitignored), regenerated on each machine.

**ONNX export (on the PC, in Docker: CPU only, nothing installed on the
host).** In `~/yolo-export`: clones of `ultralytics/yolov5` and
`marcoslucianops/DeepStream-Yolo` (commit `2894bab`), and the official
`yolov5s.pt` (v7.0 release).

```bash
cd ~/yolo-export
cp DeepStream-Yolo/utils/export_yoloV5.py yolov5/
# upstream bug at 2894bab: line 31 lacks its ':'
sed -i 's/^        if isinstance(m, Detect)$/        if isinstance(m, Detect):/' yolov5/export_yoloV5.py
docker run --rm -v "$PWD":/w -w /w/yolov5 python:3.11 bash -c '
  export DEBIAN_FRONTEND=noninteractive
  apt-get update -qq && apt-get install -y -qq libgl1 libglib2.0-0
  pip install -q torch==2.4.1 torchvision==0.19.1 --index-url https://download.pytorch.org/whl/cpu
  pip install -q -r requirements.txt onnx onnxslim onnxruntime
  wget -q https://github.com/ultralytics/yolov5/releases/download/v7.0/yolov5s.pt
  python export_yoloV5.py -w yolov5s.pt --dynamic --simplify
  chown -R 1000:1000 /w'
scp yolov5/yolov5s.onnx yolov5/labels.txt fausto@192.168.1.239:code/retail-counter/models/yolov5/
```

- **PyTorch 2.4, not the latest:** PyTorch ≥ 2.9 exports with its new
  "dynamo" exporter by default, whose ONNX TensorRT 8.5 cannot read.
- `--dynamic`: batch size decided when the engine is built (1–4 here).
- `--simplify`: folds constants, smaller graph for TensorRT.
- Result checked: **ONNX IR version 8, opset 17** (the most TensorRT 8.5
  reads), input `batch×3×640×640`, output `batch×25200×6`, 29 MB.

**Parser library (on the Jetson).**

```bash
cd ~/code/retail-counter/third_party
git clone https://github.com/marcoslucianops/DeepStream-Yolo.git
cd DeepStream-Yolo && git checkout 2894bab
CUDA_VER=11.4 make -C nvdsinfer_custom_impl_Yolo
```

`CUDA_VER=11.4` is DeepStream-Yolo's value for DeepStream 6.2 on Jetson.
Result: `third_party/DeepStream-Yolo/nvdsinfer_custom_impl_Yolo/libnvdsinfer_custom_impl_Yolo.so`,
exporting `NvDsInferParseYolo` (the parser) and `NvDsInferYoloCudaEngineGet`
(the engine builder).

**Read the parser:** `third_party/DeepStream-Yolo/nvdsinfer_custom_impl_Yolo/nvdsparsebbox_Yolo.cpp`
(~130 lines). Follow `NvDsInferParseYolo` → `decodeTensorYolo`: how the
25200×6 tensor becomes `NvDsInferParseObjectInfo` entries, and where the
confidence threshold is applied.

### 10.3 Your config: `config/pgie_yolov5.txt`

Write it yourself, starting from `config/pgie_peoplenet_b4.txt`. Paths are
relative to the config file. A `[...]` header starts a group that lasts until the next header:
`[property]` holds every key below except the three thresholds, which go
under `[class-attrs-all]` (keep the layout of the file you copied). A key
in the wrong group may be ignored without an error. What changes, and what
to decide:

| Key | PeopleNet | YOLOv5s | Why |
|---|---|---|---|
| `onnx-file` | peoplenet ONNX | `../models/yolov5/yolov5s.onnx` | |
| `labelfile-path` | 3 labels | `../models/yolov5/labels.txt` | 80 COCO names |
| `model-engine-file` | `..._b4_gpu0_int8.engine` | choose a name (see §10.4) | |
| `int8-calib-file` | yes | **remove** | no INT8 calibration table for this model |
| `network-mode` | 1 (INT8) | **2 (FP16)** | INT8 needs a calibration table; FP16 is fast on the NX |
| `infer-dims` | `3;544;960` | remove (taken from the ONNX: 640×640) | |
| `num-detected-classes` | 3 | 80 | |
| `maintain-aspect-ratio` | 0 | 1 | letterbox, as in training |
| `symmetric-padding` | — | 1 | bars on both sides |
| `output-blob-names` | two DetectNet outputs | remove | the parser knows its tensor |
| `custom-lib-path` | — | `../third_party/DeepStream-Yolo/nvdsinfer_custom_impl_Yolo/libnvdsinfer_custom_impl_Yolo.so` | |
| `parse-bbox-func-name` | — | `NvDsInferParseYolo` | |
| `engine-create-func-name` | — | `NvDsInferYoloCudaEngineGet` | |
| `filter-out-class-ids` | `1;2` (bag, face) | `1;2;…;79` | keep only person |
| `cluster-mode` | 2 | 2 | NMS |
| `nms-iou-threshold` / `pre-cluster-threshold` / `topk` | 0.5 / 0.4 / 20 | start at 0.45 / 0.25 / 300, then tune | these three go under `[class-attrs-all]` |
| `batch-size`, `gie-unique-id`, `interval`, `net-scale-factor`, `model-color-format` | | same | |

FaceDetect (`config/sgie_facenet.txt`) needs no change: it runs on
`gie-unique-id=1` class 0, and `person` is class 0 in COCO too.

### 10.4 Build the engine — **done**

Built ahead of time with `trtexec` (TensorRT's command-line tool), so the
first app run does not spend half an hour building:

```bash
cd ~/code/retail-counter/models/yolov5
/usr/src/tensorrt/bin/trtexec --onnx=yolov5s.onnx --fp16 \
  --minShapes=input:1x3x640x640 --optShapes=input:4x3x640x640 \
  --maxShapes=input:4x3x640x640 --memPoolSize=workspace:2048 \
  --saveEngine=yolov5s_b4_gpu0_fp16.engine
```

- min/opt/max shapes = batch 1 to 4, tuned for 4 (what `batch-size=4`
  needs). `workspace:2048` caps TensorRT's scratch memory at 2 GB to keep
  the NX safe (lowest free memory during the build: 1.9 GB).
- Took **29 minutes**, with no output while TensorRT timed the layers. Run
  it with a memory watchdog and watch `tegrastats`.
- trtexec's benchmark at batch 4: **41 ms per batch**, about 24 batches/s
  = ~96 frames/s of pure inference. Two cameras at 15 fps need 30.
- The config points `model-engine-file` at it. If the file is missing or
  does not match the config, `nvinfer` rebuilds it through
  `engine-create-func-name` and writes `model_b4_gpu0_fp16.engine` in the
  current directory instead.

### 10.5 Test from the command line

```bash
export DISPLAY=:1 XAUTHORITY=/run/user/1000/gdm/Xauthority
cd ~/code/retail-counter
gst-launch-1.0 \
  nvurisrcbin uri=rtsp://192.168.1.126:8554/cam1 latency=200 ! m.sink_0 \
  nvurisrcbin uri=rtsp://192.168.1.126:8554/cam2 latency=200 ! m.sink_1 \
  nvstreammux name=m batch-size=2 width=1280 height=720 live-source=1 batched-push-timeout=66666 ! \
  nvinfer config-file-path=config/pgie_yolov5.txt ! \
  nvmultistreamtiler rows=1 columns=2 width=1280 height=720 ! \
  nvvideoconvert ! nvdsosd ! nv3dsink sync=false
```

Expected: boxes on people only, labelled `person`.

### 10.6 Port it to `main.c`

1. The primary's `config-file-path`: `config/pgie_yolov5.txt` — **done**.
2. Optional: `obj->class_id == 0` in the probe. Not needed now:
   `filter-out-class-ids` removes classes 1–79 before the metadata is
   attached, so the probe (`unique_component_id == 1`) only sees people. It
   would only guard against a later config change. FaceDetect needs no
   change (`operate-on-gie-id=1`, `operate-on-class-ids=0`).

### 10.7 What to observe

- **FPS with 2 cameras** vs PeopleNet (YOLOv5s at 640×640 is heavier than
  PeopleNet INT8). If it cannot keep 15 fps per camera: `interval=1`
  (infer every other frame, the tracker fills in), or a smaller input
  (re-export with `-s 512` or `-s 416`).
- **Memory** with the watchdog: YOLO engine + FaceDetect + tracker + Smart
  Record.
- **Detections:** small or distant people that PeopleNet missed (or the
  reverse); false positives (try `pre-cluster-threshold` 0.25 → 0.4).
- **Faces** still detected inside YOLO's person boxes.

**Done when:** the app runs on both cameras with YOLOv5s for 2 minutes at
~15 fps per camera, boxes only on people, IDs and clips as before, and the
counts are in the same range as with PeopleNet.

---


## 11. Stage 5 — Zones + custom metadata (time in zone) — **done**

Goal: each camera has a zone (e.g. the checkout). For every tracked person
the app knows **how long they have been inside it**, carries that number
**as metadata on the person's object**, and a second probe further down the
pipeline reads it and **prints events to the console** (the stand-in for
what will later go to a broker or a log).

> **Design as built (differs from the first draft below):**
> - **Drawing stays in the writer** (probe A, before the tiler): zones,
>   names and feet points use camera coordinates, which are only valid
>   before `nvmultistreamtiler`. Display meta added after the tiler with
>   camera coordinates lands in the wrong place (the "double polygon").
>   Moving `nvdsosd` before the tiler was tried and drew one camera's
>   objects on the other, so it was reverted.
> - **The reader (probe B) does not need to draw.** Its job is to prove the
>   meta travels with the buffer and to *consume* it, as `nvmsgconv` would:
>   print enter / leave / dwell events.
> - **Several zones per camera:** a flat `zones[]` table where each zone
>   has a `source_id`; one `entry_times` hash table **per zone** (indexed by
>   the zone's position in `zones[]`), so overlapping zones and one person
>   in two zones work.
> - **Zones as of `be331d0`:** left/right door on camera 0, left/right aisle
>   on camera 1. The aisles are drawn where the feet points *land*, shelf
>   faces included: people behind a shelf have their box cut off by it, so
>   their feet point is higher than where they stand.

Task list item: `deepstream-user-metadata-test` (attaching your own data,
see "Metadata features" in §1). You write the code; this section is the map.

```
nvurisrcbin ×2 ─► nvstreammux ─► nvinfer (YOLO) ─► nvtracker ─► nvinfer (faces)
   ─► [probe A: zone check, WRITE ZoneMeta] ─► tiler ─► nvvideoconvert
   ─► [probe B: READ ZoneMeta, set label] ─► nvdsosd ─► sink
```

### 11.1 Concepts

- **Why metadata, not a global variable.** Probe A and probe B run on
  different elements, possibly in different threads, and at any moment
  several buffers are in flight between them. A global "seconds in zone"
  would belong to whichever frame wrote it last. Metadata is attached to
  *this* buffer's *this* object, so the reader always gets the value that
  matches the frame it is drawing. The same mechanism later feeds a message
  broker (`nvmsgconv`) or a logger instead of the OSD.
- **`NvDsUserMeta`** (`nvdsmeta.h`): a slot for your own data.
  ```c
  typedef struct _NvDsUserMeta {
    NvDsBaseMeta base_meta;   // meta_type, copy_func, release_func, ...
    void *user_meta_data;     // -> your struct
  } NvDsUserMeta;
  ```
  It can hang off a frame (`nvds_add_user_meta_to_frame`, read from
  `frame_meta->frame_user_meta_list`) or off an object
  (`nvds_add_user_meta_to_obj`, read from `obj->obj_user_meta_list`).
  Time-in-zone belongs to a person, so: **object**.
- **The three things DeepStream needs from you:**
  1. **A type ID**, so readers can tell your meta from others in the list:
     `nvds_get_user_meta_type("RETAIL.ZONE.TIME")` (call it once, keep the
     value; any unique string).
  2. **A copy function** `gpointer copy(gpointer data, gpointer user_data)`:
     `data` is the `NvDsUserMeta *`; return a **new** copy of your struct
     (`g_new` + `*dst = *src`; not `g_memdup2`, the Jetson has GLib 2.64). DeepStream calls it when metadata is
     duplicated (e.g. `tee`, `nvstreamdemux`, some converters).
  3. **A release function** `void release(gpointer data, gpointer user_data)`:
     `data` is the `NvDsUserMeta *`; free your struct and set
     `user_meta_data = NULL`. Called when the buffer is done.
  These two are the classic source of leaks (no release), double frees
  (copy returns the same pointer) and crashes (release frees something the
  pool still uses). After the OOM of §9 you know what a slow leak looks like:
  watch memory while testing this stage too.
- **The pool.** Don't `malloc` an `NvDsUserMeta`: take one with
  `nvds_acquire_user_meta_from_pool(batch_meta)`; only *your* struct is
  allocated by you.
- **In the zone = feet in the polygon.** Use the bottom-centre of the box
  (`left + width/2`, `top + height`), not its centre: a person standing
  next to the zone with their head over it is not inside. Test with
  point-in-polygon (ray casting, ~10 lines: count how many polygon edges a
  horizontal ray from the point crosses; odd = inside).
- **Coordinates.** In probe A (before the tiler) boxes are in the muxer's
  resolution, **1280×720 per camera**, so define zones in that space. After
  the tiler the boxes are scaled into the 2-view mosaic; probe B does not
  care, it only reads your meta.
- **Time.** Use the frame's timestamp, `frame_meta->buf_pts` (nanoseconds),
  not the wall clock: it is the time *of that frame*, so the value stays
  right even if the pipeline is behind.
- **State vs metadata.** Probe A still needs memory between frames: when did
  person 17 enter? Keep that in a per-source `GHashTable` (`object_id` →
  entry `buf_pts`), like `seen_people`. The **metadata** carries the
  *result* for this frame (`zone_id`, seconds). Remove a person's entry when
  they leave the zone, so the table does not grow forever.

### 11.2 Steps

1. **Define the zones.** Start hard-coded in `main.c`: one polygon per
   source, 4–8 points in 1280×720 pixels. Pick the points by pausing a
   frame of each camera (e.g. a screenshot of the window, or
   `ffmpeg -i rtsp://…/cam1 -frames:v 1 cam1.png`) and reading pixel
   coordinates in an image viewer. A config file (`GKeyFile` or YAML via
   `nvds_yml_parser`) can come later.
2. **Draw the zones** so you can see them: in probe A, per frame, take an
   `NvDsDisplayMeta` (`nvds_acquire_display_meta_from_pool`), fill
   `line_params[]` with the polygon's edges (max 16 per display meta),
   `nvds_add_display_meta_to_frame`. Check on screen that they land where
   you expect in both views.
3. **The struct and its functions:**
   ```c
   typedef struct { guint zone_id; gdouble seconds; } ZoneMeta;
   ```
   plus `zone_meta_copy` and `zone_meta_release` as in 11.1, and a global
   `static NvDsMetaType ZONE_META_TYPE` set once in `main`.
4. **Probe A — writer** (the existing probe on the face `nvinfer`'s src pad
   is a good place): for each person with an `object_id`, compute the
   feet point, test it against its source's zone, update the hash table,
   and if inside: acquire a user meta, `g_new` a `ZoneMeta`, set
   `user_meta_data`, `base_meta.meta_type`, `copy_func`, `release_func`,
   then `nvds_add_user_meta_to_obj(obj, um)`.
5. **Probe B — reader** on `nvdsosd`'s **sink** pad: for each object, walk
   `obj->obj_user_meta_list`, keep entries whose `base_meta.meta_type ==
   ZONE_META_TYPE`, and change the label: `obj->text_params.display_text`
   is a `g_malloc`'d string owned by the meta, so `g_free` it and set a new
   `g_strdup_printf("person %lu · %.0f s", …)`. Optionally change the box
   colour (`obj->rect_params.border_color`) while inside the zone.
6. **Print on exit** (in the EOS path): per source, how many people
   entered the zone and the longest stay. That is the "counter" part of
   retail-counter.

### 11.3 What to observe

- **Correctness:** the time starts when the feet cross the line, not the
  head; it stops/resets when the person leaves; both cameras use their own
  zone.
- **Tracker ID switches:** if the tracker gives someone a new ID mid-zone,
  their time restarts. Note how often it happens; that is a tracker tuning
  question for later, not a bug in your code.
- **Memory:** run 10 minutes with the watchdog. Available memory should be
  flat. If it falls steadily, check `zone_meta_release` and the hash table
  cleanup.
- **Compare later:** DeepStream's `nvdsanalytics` element does ROIs, line
  crossing and direction from a config file. Once yours works, it is worth
  trying it on the same zone and comparing; doing it by hand first is what
  teaches the metadata API.

**Done when:** both cameras show their zone; people inside it get
`person N · S s` on their box, read in probe B from your own `ZoneMeta`;
the exit summary prints per-camera counts and the longest stay; memory is
flat over 10 minutes. *(Updated in §11.4: the reader prints instead of
labelling.)*

### 11.4 Closing the stage

What is left after `be331d0`:

1. **`zone_id` in the meta.** `PolygonDwellMeta` says *whether* and *how
   long*, not *which zone*. Add `guint zone_id` and set it in
   `update_dwell`. Copy and release need no change (`*dst = *src` copies
   the new field too).
2. **Only attach when it means something.** Today one meta is attached per
   person per zone of that camera, inside or not. Decide: attach only when
   inside (the reader then needs no `is_inside` check), or keep both and
   let the reader detect enter/leave. Either is fine; know which you chose.
3. **Reader prints events, not labels.** In probe B, for each dwell meta:
   - **enter:** first frame a (person, zone) pair is inside →
     `[cam 1] person 17 entered "left aisle"`;
   - **leave:** the pair was inside last time and no longer is →
     `[cam 1] person 17 left "left aisle" after 42.3 s`;
   - don't print every frame (15 fps × people × zones floods the console).
     Leave detection needs memory in the reader too (a small set of
     "inside" pairs), or the writer can put an `event` field
     (`NONE / ENTER / LEAVE`) in the meta so the reader stays stateless.
     The second option is the better metadata exercise: the writer decides,
     the meta carries the decision, the reader only formats it.
   - People who vanish while inside (tracker loses them) never "leave":
     note it, handle it later (e.g. drop entries not seen for N seconds).
4. **Exit summary** (step 6 of 11.2), per zone: entries, unique visitors,
   longest stay.
5. **Optional: zones from a file.** `config/zones.txt` read with `GKeyFile`
   (`[zone-N]` groups with `source-id`, `name`, `points=x;y;x;y…`), so
   tuning points needs no rebuild. `zones[]` becomes
   `static Zone zones[MAX_ZONES]` + `num_zones`; `entry_times` is sized
   by `MAX_ZONES`; names from `g_key_file_get_string` must be freed.
6. **Watch memory** for 10 minutes (11.3).

**Done when:** every camera draws its zones; the console shows one line
per enter and per leave, with zone name and seconds, read in probe B from
your own meta; the exit summary prints per zone; memory is flat.

## 12. Stage 8 — Graphviz pipeline graphs — **done**

Goal: a picture of the real pipeline, every element and pad with its
negotiated caps. Useful for debugging, and for showing the work.
Reference: https://embeddedartistry.com/blog/2018/02/22/generating-gstreamer-pipeline-graphs/

### 12.1 Concepts

- GStreamer can write the pipeline as a Graphviz `.dot` file. It does so
  only if the environment variable `GST_DEBUG_DUMP_DOT_DIR` is set (to an
  existing directory) **before `gst_init`**; otherwise the calls do nothing.
- `gst-launch-1.0` dumps automatically at each state change. In your own
  app you call the macro yourself:
  `GST_DEBUG_BIN_TO_DOT_FILE(GST_BIN(pipeline), GST_DEBUG_GRAPH_SHOW_ALL, "name")`.
- **When:** caps are only negotiated once data flows, so dump when the
  pipeline reaches PLAYING (a graph at NULL/READY shows elements with no
  caps). `nvurisrcbin` creates its inner elements dynamically, which is
  another reason to dump late.
- The detail flags (`GST_DEBUG_GRAPH_SHOW_ALL`, `..._MEDIA_TYPE`,
  `..._CAPS_DETAILS`, …) control how much text goes in each box; `ALL`
  is large but complete.

### 12.2 Steps

1. In `bus_call`, handle `GST_MESSAGE_STATE_CHANGED`; keep only messages
   whose source is the pipeline itself (`GST_MESSAGE_SRC(msg) ==
   GST_OBJECT(pipeline)`; every element posts one), parse with
   `gst_message_parse_state_changed`, and dump when `new_state ==
   GST_STATE_PLAYING`. The pipeline needs to be reachable from `bus_call`
   (its `data` argument or a global).
2. Run with `GST_DEBUG_DUMP_DOT_DIR=/tmp/dots ./retail-counter …`.
3. Render: `dot -Tpng file.dot -o pipeline.png` (or `-Tsvg`, better for
   zooming). If `dot` is not on the Jetson (`sudo apt install graphviz`),
   copy the `.dot` to the PC and render there.
4. Optionally also dump on `GST_MESSAGE_ERROR`, to see the state at the
   moment of failure.

**Done when:** a PNG/SVG of the running two-camera pipeline, where you can
point at each element of the diagram in §11 and read the caps between
`nvstreammux` and `nvinfer` (batch, NVMM memory, resolution).

## 13. Stages 9 + 10b — Tensor meta and FacialLandmarks (FPENet) — **done**

Goal: run a model `nvinfer` cannot parse by itself, read its raw output
tensors in a probe, and turn them into results. The task list has two
items that meet here: `deepstream-infer-tensor-meta-test` and the
FacialLandmarks part of "YoloV5 → FaceDetect → FacialLandmarks → Tracker".
Model: https://catalog.ngc.nvidia.com/orgs/nvidia/models/tlt_fpenet

```
… ─► nvinfer (YOLO) ─► nvtracker ─► nvinfer (faces) ─► nvinfer (FPENet,
     secondary on faces, output-tensor-meta=1) ─► [probe: parse tensors,
     draw 80 points] ─► tiler ─► …
```

### 13.1 Concepts

- **`output-tensor-meta=1`** in an `nvinfer` config: besides (or instead
  of) its own parsing, `nvinfer` attaches the raw output layers as
  `NvDsInferTensorMeta` user meta (`NVDSINFER_TENSOR_OUTPUT_META`). For a
  primary it hangs off the **frame**, for a secondary off the **object**
  it ran on, i.e. the face. Same user-meta list walk as in §11, a
  different `meta_type`.
- **What is inside:** `num_output_layers`, `output_layers_info[i]`
  (name, dims, data type) and `out_buf_ptrs_host[i]` (the data, already on
  the CPU). It is the same `NvDsInferLayerInfo` the YOLO parser receives
  (§10): this time you do the parsing in a probe.
- **`network-type=100`** ("other"): tells `nvinfer` not to try to parse the
  output as detector or classifier. With `output-tensor-meta=1` that is
  how a custom model is run.
- **Secondary on faces:** `process-mode=2`, `operate-on-gie-id` = the face
  model's `gie-unique-id`, and `operate-on-class-ids` for the face class.
- **FPENet:** input is a small grayscale face crop (80×80, one channel);
  output is 80 facial keypoints (x, y) plus a confidence each. **Check the
  real layer names and shapes** of the model you download (trtexec prints
  them, or list `output_layers_info` in the probe) before writing the
  parser. Keypoints come in the **crop's** coordinates (80×80): scale them
  back with the face box (`left + x * width / 80`, same for y).
- The sample `deepstream-infer-tensor-meta-test` (in
  `sources/apps/sample_apps/`) is the reference for the walk and for
  `network-type=100`; read it, then write it in your app.

### 13.2 Steps

1. **Get the model and build the engine** (trtexec as in §10.4, small
   batch: faces per batch can be many, so set a max batch of e.g. 16 and
   watch memory). Note input/output names and shapes.
2. **Config** `config/sgie_fpenet.txt`: model files, `network-type=100`,
   `output-tensor-meta=1`, `process-mode=2`, `operate-on-gie-id`,
   `gie-unique-id=3`, `model-color-format=2` (grayscale),
   `net-scale-factor` per the model card, `batch-size`.
3. **Add the element** after the face `nvinfer`; move the writer probe
   after it (or add a second probe there).
4. **First probe: just list.** For each face object, find the tensor meta
   and print each layer's name and dims once. Confirm it matches step 1.
5. **Parse:** cast `out_buf_ptrs_host[i]` to `float *`, read 80 (x, y)
   pairs and confidences, scale to frame coordinates.
6. **Draw:** 80 small circles per face; that is 5 display metas per face
   with 16 circles each, so your `next_circle` helper's rollover is
   exactly what this needs. Skip low-confidence points.
7. **Measure:** FPS before and after with 2 cameras and several faces.
   Secondary models run once per object, so cost grows with the number of
   faces; `interval` or `secondary-reinfer-interval` (or only running on
   faces bigger than N pixels: `input-object-min-width/height`) are the
   knobs.

**Done when:** each detected face shows its landmarks in the right place
on both cameras, parsed by your probe from `NvDsInferTensorMeta`; you can
explain what `network-type=100` and `output-tensor-meta` change; FPS
measured. That closes stage 9 and the two-source pipeline item (10b).

---

## 14. Stage 13 — Primary → classifier on a fixed ROI: the drive-thru lane

**List item:** *"Generar Pipeline: Primario(Yolo/PeopleNet/…) ->
Secundario(Nvidia Color/…). El modelo secundario clasificador debe
ejecutarse en un ROI estático predefinido."* (8 h)

**Use case:** the store gets a 4th camera on its **parking / drive-thru
lane** (`cam4` in the simulator). YOLOv5 (already the primary) now also
finds **cars**, and NVIDIA's **CarColor** classifier (the "Nvidia Color"
of the list; ships with DeepStream) runs **only on cars inside the
drive-thru lane** of that camera. The app prints `[CAR]` events next to
`[ZONE]` and `[PERSON]`. All of it goes in `retail-counter`.

### 14.1 Concepts

- **Normally** a secondary `nvinfer` crops every object itself (its only
  filters are `operate-on-class-ids` and `input-object-min/max-*`). It has
  no notion of "only inside this region".
- **`nvdspreprocess`** is the DeepStream element for that. In **object
  mode** (`process-on-frame=0`) it sits before the classifier, takes the
  objects of one gie and class, keeps only those **inside the ROIs** you
  list (`process-on-all-objects=0`), crops and scales them, builds the
  input tensor and attaches it as metadata.
- **"Inside" means "overlaps":** an object is taken if its box touches
  the ROI rectangle at all (`gstnvdspreprocess.cpp`, the check after
  `process_on_all_objects`). So a thin band across the lane is enough.
  ROIs are rectangles only: for a polygon zone, use its bounding box.
- The classifier `nvinfer` then runs with **`input-tensor-meta=TRUE`**:
  it skips its own cropping and scaling and uses that tensor. Results
  still land on each object as **classifier meta**, as with any classifier.
- **ROIs per camera:** each `[group-N]` has `src-ids` and
  `roi-params-src-<id>=left;top;width;height` (repeat the 4 numbers for
  more rectangles), in **streammux coordinates** (1280×720, before the
  tiler). A group with `src-ids=3` leaves cams 0–2 untouched.
- **Limitation:** with `nvdspreprocess` the classifier needs
  `classifier-async-mode=0`.
- **Gie ids chain** (the usual source of "nothing happens"):
  YOLO `gie-unique-id=1` → preprocess `operate-on-gie-id=1`,
  `target-unique-ids=4` → classifier `gie-unique-id=4` (2 and 3 are
  already facenet and FPENet).
- **Class ids:** COCO (YOLO) car = **2**. The sample configs say 0,
  because NVIDIA's resnet10 detector has car = 0.
- **Cars will not be counted as people:** `is_tracked_person` and both
  face models already filter on class 0. The tracker gives cars ids too,
  which `[CAR]` events can use.

Reference sample (read it, do not run it):
`/opt/nvidia/deepstream/deepstream/sources/apps/sample_apps/deepstream-preprocess-test/`
(`config_preprocess_sgie.txt` is the object-mode config).

### 14.2 Steps

1. **cam4, the parking camera** — **done**: the simulator serves
   `rtsp://192.168.1.126:8554/cam4` (DeepStream's `sample_720p.mp4`, as
   `videos/parking-lot.mp4`). Run the app with 4 URIs (`MAX_SOURCES` is
   already 4; the tiler goes 2×2). Pick the "drive-thru lane": one lane
   of the road, as a rectangle in 1280×720.
2. **Model files you can write next to.** The engine is built next to the
   model and `/opt` needs sudo, so copy the model:
   ```bash
   cp -r /opt/nvidia/deepstream/deepstream/samples/models/Secondary_CarColor models/carcolor
   ```
   (`models/` is gitignored.) Input layer `input_1`, 3×224×224, BGR,
   mean file `mean.ppm`, output `predictions/Softmax`, 12 colours in
   `labels.txt`.
3. **YOLO keeps cars:** in `config/pgie_yolov5.txt`, take **2** out of
   `filter-out-class-ids` (and update the comment above it). Same engine.
   Run once: cars now get boxes on cam4, and the counts, zones and clips
   on cams 1–3 behave as before.
4. **`config/preprocess_driveway.txt`:** start from the sample's
   `config_preprocess_sgie.txt`, then:
   - `target-unique-ids=4`, `operate-on-gie-id=1`, `process-on-frame=0`
   - `processing-width/height=224`, `network-input-shape=16;3;224;224`
     (batch 16 = the classifier's `batch-size`)
   - `network-color-format=1` (BGR), `tensor-name=input_1`
   - `[user-configs]`: `pixel-normalization-factor=1`, `mean-file=` the
     **absolute** path of `models/carcolor/mean.ppm`
   - one `[group-0]`: `src-ids=3`, `operate-on-class-ids=2`,
     `process-on-all-objects=0`, `roi-params-src-3=480;586;800;134` (the
     bounding box of the "drive-thru lane" zone in `main.c`),
     `input-object-min-width/height=64`
5. **`config/sgie_carcolor.txt`:** start from
   `/opt/nvidia/deepstream/deepstream/samples/configs/deepstream-app/config_infer_secondary_carcolor.txt`:
   - model, mean, labels, calibration and engine paths → `../models/carcolor/`
   - `gie-unique-id=4`, `operate-on-gie-id=1`, `operate-on-class-ids=2`
   - `classifier-async-mode=0`, `batch-size=16`
   - drop `input-object-min-*` (the preprocess filters now)
6. **Into the pipeline** (`src/main.c`): two new elements after
   `sgie_landmarks`:
   ```
   … → sgie_landmarks → nvdspreprocess(config-file) →
       nvinfer(sgie_carcolor, input-tensor-meta=TRUE) → nvvidconvcaps → retailcv → tiler → …
   ```
   NULL check, `gst_bin_add_many`, the first `link_many`.
7. **`[CAR]` events, in the reader probe:** for each object with
   `class_id == 2` on the drive-thru camera, walk
   `obj->classifier_meta_list` → `NvDsClassifierMeta` → `label_info_list`
   → `NvDsLabelInfo` (`result_label`, `result_prob`). Print once per car
   (a hash set of car ids, like `seen_people`):
   `[CAR] cam 3: car 41 in drive-thru lane: red (0.83)`.
   Remember the tiler: take the camera from what you know (the lane is on
   cam 3), not from `frame_meta->source_id`.
8. **Draw the lane** — **done**: zone 5 "drive-thru lane" on cam 3 in
   `main.c`. Its enter/leave events stay people-only unless you widen
   that check. If you move it, update `roi-params-src-3` too.
9. **Observe:** cars outside the lane have no colour, cars inside get one.
   Move the rectangle and check again. FPS with 4 cameras, before and
   after adding the classifier.

**If nothing is classified:** check the gie-id chain (1 → 4), class 2 vs
0, `network-input-shape` batch = `batch-size`, `tensor-name=input_1`,
`src-ids=3`, and run with `GST_DEBUG=nvdspreprocess:5`.

**Done when:** on cam 4, only cars inside the drive-thru lane show a
colour label (on screen and in `[CAR]` lines); cams 1–3 work as before;
you can explain what `nvdspreprocess` does and why the classifier needs
`input-tensor-meta`.

---

## 15. Stage 11 — ONet (MTCNN): nvinfer, OpenCV, then in the plugin

**List item:** *"Implementación de ONet en plugin"* (40 h): read MTCNN;
pipeline with **FaceDetect as the primary**; **ONet as a secondary**;
**ONet with OpenCV**; **ONet inside the OpenCV plugin**, in that pipeline.
Parts 1–6 of `plugins/retailcv/GUIDE.md` were the "OpenCV plugin
(introduction)" item.

### 15.1 Concepts

- **MTCNN** is three networks in a row: **PNet** proposes face boxes over
  an image pyramid, **RNet** refines them, **ONet** gives the final box,
  a face score and **5 landmarks** (both eyes, nose, both mouth corners).
  Here **FaceDetect replaces PNet + RNet**; ONet runs only on its faces.
- **ONet input:** 3×48×48, **RGB**, each value `(x − 127.5) × 0.0078125`.
- **ONet outputs** (layer names in the prototxt):
  - `prob1`: 2 values, (not face, face): index 1 is the face score
  - `conv6-2`: 4 box corrections, relative to the box width/height
  - `conv6-3`: 10 values, **x1…x5 then y1…y5**, relative to the box:
    `x = left + width·v[i]`, `y = top + height·v[i+5]`
- **Two quirks** (from jkjung's code):
  - **Transposed input.** The original models were trained in MATLAB, so
    the crops must be **transposed** (H↔W) before they go in:
    `cv2.transpose(cv2.resize(crop, (48, 48)))`. `nvinfer` cannot do that;
    OpenCV can (one call).
  - **Square crops.** MTCNN makes each box square before ONet
    (`convert_to_1x1`). FaceDetect boxes are taller than wide.
- **The `_relu` files** replace PReLU with ReLU + Scale + Eltwise layers,
  an old TensorRT workaround. They are Caffe models: `nvinfer` reads them
  with `model-file`/`proto-file` (like CarColor), OpenCV with
  `cv::dnn::readNetFromCaffe`.

### 15.2 Read (≈1 h)

- Blog: <https://jkjung-avt.github.io/tensorrt-mtcnn/>
- Code: `utils/mtcnn.py` in <https://github.com/jkjung-avt/tensorrt_demos>,
  only `class TrtONet` (`detect`) and `generate_onet_outputs`.

### 15.3 Get the model

```bash
mkdir -p models/onet && cd models/onet
wget https://raw.githubusercontent.com/jkjung-avt/tensorrt_demos/master/mtcnn/det3_relu.prototxt
wget https://raw.githubusercontent.com/jkjung-avt/tensorrt_demos/master/mtcnn/det3_relu.caffemodel
```

### 15.4 Pipeline with FaceDetect as the primary

- `config/pgie_facenet.txt`: copy `sgie_facenet.txt` with
  `process-mode=1`, `gie-unique-id=1`, no `operate-on-*`.
- A small app `apps/face-onet/face_onet.c` (same skeleton as the ROI app):
  `nvurisrcbin(cam3, the face video) → nvstreammux → nvinfer(facenet) →
  nvvideoconvert → nvdsosd → nv3dsink`. Boxes on faces = this step done.

### 15.5 ONet as an `nvinfer` secondary

- `config/sgie_onet.txt`: `proto-file`/`model-file` (the two files),
  `model-engine-file` in `models/onet/`, `force-implicit-batch-dim=1`,
  `batch-size=16`, `network-mode=2`,
  `net-scale-factor=0.0078125`, `offsets=127.5;127.5;127.5`,
  `model-color-format=0` (RGB), `output-blob-names=prob1;conv6-2;conv6-3`,
  `network-type=100`, `output-tensor-meta=1`, `process-mode=2`,
  `operate-on-gie-id=1`, `operate-on-class-ids=0`, `gie-unique-id=2`.
- Add it after facenet. Probe: the same pattern as your FPENet
  `find_landmarks` (layers by name), then the formula from 15.1 for the 5
  points; draw 5 circles; print the face score.
- **Expect poor points**: `nvinfer` feeds the crop untransposed and
  stretched, not the way ONet was trained. Note what you see; 15.6 is the
  comparison.

### 15.6 ONet with OpenCV, standalone

A small C++ test, `tools/onet_test.cpp`, on one face crop saved as a JPEG:

1. `cv::dnn::readNetFromCaffe(prototxt, caffemodel)`
2. Make the crop square, `cvtColor` BGR→RGB, `resize` to 48×48, then
   `cv::transpose`
3. `cv::dnn::blobFromImage(img, 0.0078125, cv::Size(),
   cv::Scalar(127.5, 127.5, 127.5), false, false)`
4. `net.setInput(blob)`; `net.forward(outs, {"prob1", "conv6-2", "conv6-3"})`
5. Print the score; draw the 5 points (15.1 formula) on the crop; `imwrite`.

Build: `g++ onet_test.cpp -o onet_test $(pkg-config --cflags --libs opencv4)`.
Then try **without** the transpose to see why it matters.

### 15.7 ONet inside `retailcv` (GUIDE Part 7)

- **Properties:** `onet` (boolean) and `onet-dir` (string: where the two
  model files are). Passthrough only when neither `blur` nor `onet` is on.
- **The network as a member:** the struct is C, `cv::dnn::Net` is C++, so
  keep a pointer (`cv::dnn::Net *net`): `new` + `readNetFromCaffe` in
  `start`, `delete` in `stop`. Fail `start` with `GST_ELEMENT_ERROR` if
  the files are missing.
- **`transform_ip`:** map the surface exactly as for blur. For each face
  object (`gie-id`): ROI of the RGBA `cv::Mat` → `cvtColor` RGBA→RGB →
  the 15.6 preprocessing → `forward` → 5 points in frame coordinates.
- **Output:** start by drawing with `cv::circle` straight onto the pixels
  (you already write pixels for blur). Optional later: attach the points
  as display meta or user meta instead, so nvdsosd or a probe uses them.
- **Pipeline:** 15.4's app with
  `nvvideoconvert → capsfilter(RGBA, NVMM) → retailcv onet=true` before
  nvdsosd, as in the main app.
- **Measure:** milliseconds per face. OpenCV DNN on this Jetson most likely
  runs on the **CPU** (OpenCV without CUDA), unlike nvinfer's TensorRT on
  the GPU: that trade-off is part of the answer.

**Done when:** the plugin draws 5 points on each face, in the right
places, in the FaceDetect pipeline; you can compare the nvinfer (15.5)
and OpenCV (15.7) results and explain the difference (transpose, square
crops, CPU vs GPU).
