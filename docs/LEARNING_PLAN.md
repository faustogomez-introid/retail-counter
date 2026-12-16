# Learning plan

A running log of the plan for `retail-counter`: what to build, in what order and
why, plus the step-by-step instructions for each stage. New stages are appended
as the project advances.

**Hardware:** Jetson Xavier NX · JetPack 5 (L4T R35.3.1) · DeepStream 6.2 ·
TensorRT 8.5.2 · CUDA 11.4

---

## 1. Order of work

The assigned task list follows the DeepStream sample apps (test1 → test2 →
test3 → metadata samples → custom models). Each stage below is first run as the
stock sample, then rebuilt inside `retail-counter`.

| # | Stage | Matching sample / task | Status |
|---|---|---|---|
| 0 | File in, video out (`uridecodebin → nvstreammux → sink`) | — | done |
| 1 | **Inference + OSD** with PeopleNet | `deepstream-test1` + "engines, config, NvInfer… PeopleNet" | **next** |
| 2 | Probe: count people per frame | `deepstream-test1` | |
| 3 | Tracker (`nvtracker`), then a secondary model | `deepstream-test2` | |
| 4 | JPEG snapshots of detected objects | `deepstream-image-meta-test` | |
| 5 | Zones (ROIs) + custom metadata (time in zone) | `deepstream-user-metadata-test` | |
| 6 | Multiple sources + RTSP input, `nvmultistreamtiler` | `deepstream-test3` | |
| 7 | RTSP output / save to file in H.265 (optional) | test1–3 variants | |
| 8 | Graphviz pipeline graphs | `GST_DEBUG_DUMP_DOT_DIR` | |
| 9 | Raw tensor output + custom parsing | `deepstream-infer-tensor-meta-test` | |
| 10 | PeopleNet → FaceDetect; YoloV5 → FaceDetect → FacialLandmarks → Tracker (2 sources) | | |
| 11 | OpenCV plugin, ONet (MTCNN) as secondary | `deepstream-opencv-test` | |
| 12 | Pose estimation (ResNet18 / DenseNet) | `deepstream_pose_estimation` | |
| 13 | Primary → secondary classifier on a fixed ROI | | |

### Why this order

- **Inference before RTSP.** `uridecodebin` already accepts `rtsp://` URIs, so
  RTSP *input* is nearly free and only matters once there are several sources
  (stage 6). RTSP/H.265 *output* only changes the end of the pipeline
  (`nvv4l2h265enc → rtph265pay` or a file) and is optional.
- **PeopleNet from the start**, not the sample's `Primary_Detector` (resnet10:
  car / bicycle / person / roadsign), which is weak on people indoors. The task
  list moves to PeopleNet anyway, so the config is written once.
  Still run stock `deepstream-test1` once, as a known-good baseline.
- **Run each stock sample first** (~30 min each) before porting it: a working
  reference makes your own version much easier to debug.

### What the metadata samples are for

All three are about getting your own data into or out of DeepStream's metadata.

| Sample | Teaches | Use in this project | When |
|---|---|---|---|
| `deepstream-user-metadata-test` | Attaching your own data (`NvDsUserMeta`) to a frame or object, with copy/release functions, and reading it downstream | Carry "person 17 has been in the checkout zone for 42 s" through the pipeline | Once zones exist (stage 5) |
| `deepstream-image-meta-test` | GPU JPEG encoding of frames / object crops (`nvds_obj_enc_*`) attached as metadata | Snapshot of each person on entry; visual check of boxes | Right after the tracker (stage 4) |
| `deepstream-infer-tensor-meta-test` | `output-tensor-meta=1`: get the raw network output and decode it yourself in a probe | Needed for ONet, FacialLandmarks, Pose — not for PeopleNet | Just before those models (stage 9) |

---

## 2. Test footage

For now: `media/sample_720p.h264` (a street: people and cars — PeopleNet
should box the people and ignore the cars).

DeepStream also ships `sample_office.mp4` and `sample_cam6.mp4` in
`/opt/nvidia/deepstream/deepstream/samples/streams/` (not yet reviewed).
`uridecodebin` reads `.mp4`/`.mov` directly, no conversion needed.

Real store footage, to get later:

| Source | Notes |
|---|---|
| Pexels / Pixabay ("supermarket", "grocery store", "shop cctv", "store entrance") | Free licence, download 720p/1080p |
| CAVIAR dataset (Edinburgh) | Real shopping-centre corridor CCTV, 384×288, has ground truth |
| Own phone recording | Hold above head, aim down at an aisle or doorway |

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

```ini
[property]
gpu-id=0
# --- preprocessing (from NVIDIA's nvinfer_config.txt) ---
net-scale-factor=0.00392156862745098   # 1/255: pixels 0-255 -> 0-1
model-color-format=0                   # 0 = RGB
infer-dims=3;544;960                   # C;H;W of the network input
maintain-aspect-ratio=0

# --- model files ---
onnx-file=../models/peoplenet/resnet34_peoplenet_int8.onnx
int8-calib-file=../models/peoplenet/resnet34_peoplenet_int8.txt
labelfile-path=../models/peoplenet/labels.txt
model-engine-file=../models/peoplenet/resnet34_peoplenet_int8.onnx_b1_gpu0_int8.engine

# --- how to run it ---
batch-size=1                # must match nvstreammux batch-size
network-mode=1              # 0=FP32 1=INT8 2=FP16
network-type=0              # 0 = detector
num-detected-classes=3
gie-unique-id=1             # this nvinfer's ID (matters once a secondary is added)
interval=0                  # infer every frame (raise later to save GPU)

# --- output parsing (DetectNet_v2: coverage grid + bbox grid) ---
output-blob-names=output_cov/Sigmoid:0;output_bbox/BiasAdd:0
cluster-mode=2              # 2 = NMS

[class-attrs-all]
pre-cluster-threshold=0.4   # minimum confidence
nms-iou-threshold=0.5
topk=20
```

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

## Next: Stage 2 — counting probe

_To be written._
