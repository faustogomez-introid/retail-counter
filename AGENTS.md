# Agent instructions: regenerating untracked artifacts

This repo only tracks source, configs and docs. Models, TensorRT engines,
test videos and build outputs are **not in git** and must be regenerated on
each machine. This file tells an agent exactly how.

## Target machine

Everything below runs **on the Jetson**, not on a PC:

- Jetson Xavier NX, JetPack 5 (L4T R35.3.1), Ubuntu 20.04 (glibc 2.31)
- DeepStream 6.2 at `/opt/nvidia/deepstream/deepstream` (symlink to `deepstream-6.2`)
- TensorRT 8.5.2 (`/usr/src/tensorrt/bin/trtexec`), CUDA 11.4
- Repo at `~/code/retail-counter`; all commands below start from the repo root

TensorRT engines are compiled for **one GPU + TensorRT version**. Never copy
`.engine` files between machines; rebuild them.

## Rules

- **Never commit** anything under `models/`, `media/sample-videos/`, or any
  `*.engine` (see `.gitignore`). Models are under NVIDIA's model licence; the
  videos are Intel's (CC-BY 4.0).
- **Do not edit `config/*.txt`** to fit the artifacts. The artifacts must match
  the names the configs already use (listed below).
- Steps are idempotent: skip a step when its output already exists, unless
  asked to rebuild.
- The board's fan was faulty (0 RPM) until December 2026 and has been
  repaired. Still check temperatures before and after engine builds, and stop
  if CPU/GPU exceed ~85 °C:
  `for z in /sys/class/thermal/thermal_zone*; do echo "$(cat $z/type) $(( $(cat $z/temp)/1000 ))"; done`
- No passwordless `sudo`. Nothing here needs it.

## Untracked artifacts

| Path | What | How it is produced |
|---|---|---|
| `retail-counter`, `src/*.o` | The app | `make` |
| `third_party/l4t-35.2.1/libnvjpeg.so` | L4T R35.2.1 JPEG library, only for DeepStream 6.2 on a newer L4T (see `docs/LEARNING_PLAN.md` §8.2) | downloaded by `make` itself when needed (needs internet, `curl`, `dpkg-deb`) |
| `thumbs/` | JPEG thumbnails written by the app | running the app |
| `clips/` | Event clips (Smart Record) written by the app | running the app |
| `models/yolov5/yolov5s.onnx`, `labels.txt` | YOLOv5s (COCO, 80 classes) as ONNX: IR 8, opset 17, dynamic batch | exported **on a PC** with Docker (`docs/LEARNING_PLAN.md` §10.2), then copied here; cannot be exported on the Jetson |
| `third_party/DeepStream-Yolo/` | DeepStream-Yolo at commit `2894bab`; its `nvdsinfer_custom_impl_Yolo/libnvdsinfer_custom_impl_Yolo.so` is the YOLO parser | `git clone` + `CUDA_VER=11.4 make -C nvdsinfer_custom_impl_Yolo` (§10.2) |
| `media/sample-videos/` | Intel test videos (17 `.mp4`) | shallow `git clone` (step 2) |
| `models/peoplenet/` | PeopleNet ONNX, INT8 calibration, labels | NGC download (step 3) |
| `models/facenet/` | FaceDetect `.etlt`, INT8 calibration, `labels.txt` | NGC download (step 4) |
| `models/peoplenet/resnet34_peoplenet_int8.onnx_b1_gpu0_int8.engine` | PeopleNet engine, batch 1 | `trtexec` (step 5a), used by `config/pgie_peoplenet.txt` |
| `models/peoplenet/resnet34_peoplenet_int8.onnx_b4_gpu0_int8.engine` | PeopleNet engine, batch 1–4 | `trtexec` (step 5b), used by `config/pgie_peoplenet_b4.txt` (what `main.c` loads) |
| `models/facenet/model.etlt_b16_gpu0_fp16.engine` | FaceDetect engine, batch 16, FP16 | `tao-converter` (step 6), used by `config/sgie_facenet.txt` |

`media/sample_720p.h264` **is** tracked; nothing to do for it.

## Step 1 — prerequisites check

```bash
test -d /opt/nvidia/deepstream/deepstream-6.2 && test -x /usr/src/tensorrt/bin/trtexec \
  && command -v wget unzip git make >/dev/null && echo OK
```

Stop and report if this does not print `OK`.

## Step 2 — test videos

```bash
cd ~/code/retail-counter/media
[ -d sample-videos ] || git clone --depth 1 https://github.com/intel-iot-devkit/sample-videos.git
ls sample-videos/*.mp4 | wc -l    # expect 17
```

## Step 3 — PeopleNet model

NGC `nvidia/tao/peoplenet`, version `pruned_quantized_decrypted_v2.3.3`
(plain ONNX, no key).

```bash
cd ~/code/retail-counter
mkdir -p models/peoplenet && cd models/peoplenet
if [ ! -f resnet34_peoplenet_int8.onnx ]; then
  wget -q --content-disposition -O peoplenet.zip \
    'https://api.ngc.nvidia.com/v2/models/nvidia/tao/peoplenet/versions/pruned_quantized_decrypted_v2.3.3/zip'
  unzip -oq peoplenet.zip && rm peoplenet.zip
fi
ls   # labels.txt  nvinfer_config.txt  resnet34_peoplenet_int8.onnx  resnet34_peoplenet_int8.txt
head -1 resnet34_peoplenet_int8.txt   # TRT-8503-EntropyCalibration2
```

## Step 4 — FaceDetect model

NGC `nvidia/tao/facenet`, version `pruned_quantized_v2.0.1` (encrypted
`.etlt`, key `nvidia_tlt`). The zip has no labels file; create it.

```bash
cd ~/code/retail-counter
mkdir -p models/facenet && cd models/facenet
if [ ! -f model.etlt ]; then
  wget -q --content-disposition -O facenet.zip \
    'https://api.ngc.nvidia.com/v2/models/nvidia/tao/facenet/versions/pruned_quantized_v2.0.1/zip'
  unzip -oq facenet.zip && rm facenet.zip
fi
echo face > labels.txt
ls   # int8_calibration.txt  labels.txt  model.etlt
```

## Step 5 — PeopleNet engines (`trtexec`, several minutes each)

The input name `input_1:0` contains a colon, so it must reach `trtexec` wrapped
in single quotes. **Put the command in a script file and run it with `bash`**;
passing it inline through `ssh '...'` breaks the quoting.

### 5a — batch 1

```bash
cat > /tmp/build_peoplenet_b1.sh <<'EOF'
cd ~/code/retail-counter/models/peoplenet || exit 1
[ -f resnet34_peoplenet_int8.onnx_b1_gpu0_int8.engine ] && { echo "exists"; exit 0; }
/usr/src/tensorrt/bin/trtexec \
  --onnx=resnet34_peoplenet_int8.onnx \
  --int8 --calib=resnet34_peoplenet_int8.txt \
  --minShapes=\'input_1:0\':1x3x544x960 \
  --optShapes=\'input_1:0\':1x3x544x960 \
  --maxShapes=\'input_1:0\':1x3x544x960 \
  --saveEngine=resnet34_peoplenet_int8.onnx_b1_gpu0_int8.engine \
  > /tmp/trtexec_b1.log 2>&1
echo "exit=$?"; grep -E "PASSED|FAILED|Throughput" /tmp/trtexec_b1.log
EOF
bash /tmp/build_peoplenet_b1.sh
```

### 5b — batch 1 to 4 (the one `main.c` uses)

Same command with `optShapes`/`maxShapes` at batch 4 and the `_b4_` name. One
engine serves 1–4 sources.

```bash
cat > /tmp/build_peoplenet_b4.sh <<'EOF'
cd ~/code/retail-counter/models/peoplenet || exit 1
[ -f resnet34_peoplenet_int8.onnx_b4_gpu0_int8.engine ] && { echo "exists"; exit 0; }
/usr/src/tensorrt/bin/trtexec \
  --onnx=resnet34_peoplenet_int8.onnx \
  --int8 --calib=resnet34_peoplenet_int8.txt \
  --minShapes=\'input_1:0\':1x3x544x960 \
  --optShapes=\'input_1:0\':4x3x544x960 \
  --maxShapes=\'input_1:0\':4x3x544x960 \
  --saveEngine=resnet34_peoplenet_int8.onnx_b4_gpu0_int8.engine \
  > /tmp/trtexec_b4.log 2>&1
echo "exit=$?"; grep -E "PASSED|FAILED|Throughput" /tmp/trtexec_b4.log
EOF
bash /tmp/build_peoplenet_b4.sh
```

Expected: `&&&& PASSED`. Warnings like *"Device memory is insufficient to use
tactic … Skipping tactic"* are normal. Reference on this board (20 W mode):
~34 qps at batch 4.

## Step 6 — FaceDetect engine (`tao-converter`)

`trtexec` cannot read the encrypted `.etlt`. Use `tao-converter` built for
TensorRT 8.5.2 on aarch64 (installed in `~/.local/bin` on this board; download
it if missing). FP16 because the INT8 calibration table was made with
TensorRT 8.0 (`TRT-8001`).

```bash
mkdir -p ~/.local/bin
[ -x ~/.local/bin/tao-converter ] || {
  wget -q -O ~/.local/bin/tao-converter \
    'https://api.ngc.nvidia.com/v2/resources/nvidia/tao/tao-converter/versions/v4.0.0_trt8.5.2.2_aarch64/files/tao-converter'
  chmod +x ~/.local/bin/tao-converter; }

cd ~/code/retail-counter/models/facenet
[ -f model.etlt_b16_gpu0_fp16.engine ] || \
TRT_LIB_PATH=/usr/lib/aarch64-linux-gnu TRT_INCLUDE_PATH=/usr/include/aarch64-linux-gnu \
~/.local/bin/tao-converter \
  -k nvidia_tlt \
  -d 3,416,736 \
  -o output_cov/Sigmoid,output_bbox/BiasAdd \
  -t fp16 \
  -m 16 \
  -e model.etlt_b16_gpu0_fp16.engine \
  model.etlt
ls -la model.etlt_b16_gpu0_fp16.engine
```

Fallback: if `tao-converter` fails, skip this step. `nvinfer` builds the same
engine on the app's first run from `tlt-encoded-model` + `tlt-model-key` in
`config/sgie_facenet.txt` (several minutes, no output meanwhile).

## Step 7 — build and verify

The `Makefile` finds DeepStream and CUDA through the
`/opt/nvidia/deepstream/deepstream` and `/usr/local/cuda` symlinks and adds
`-DPLATFORM_TEGRA` only on aarch64. On DeepStream 6.2 with an L4T other than
R35.2.1 it also downloads `third_party/l4t-35.2.1/libnvjpeg.so` (one-time,
about 8 MB) and links the app to it; this is expected, not an error.

```bash
cd ~/code/retail-counter
make
readelf -d retail-counter | grep -i rpath   # on this board: $ORIGIN/third_party/l4t-35.2.1 first

# every engine named in a config exists
for f in $(grep -h '^model-engine-file=' config/*.txt | cut -d= -f2); do
  test -f "config/$f" && echo "ok   $f" || echo "MISS $f"
done

# headless smoke test (no display needed): 2 sources, PeopleNet b4, tracker, FaceDetect
V=$PWD/media/sample-videos
timeout 180 gst-launch-1.0 \
  uridecodebin uri=file://$V/face-demographics-walking.mp4 ! m.sink_0 \
  uridecodebin uri=file://$V/people-detection.mp4 ! m.sink_1 \
  nvstreammux name=m batch-size=2 width=1280 height=720 ! \
  nvinfer config-file-path=config/pgie_peoplenet_b4.txt ! \
  nvtracker ll-lib-file=/opt/nvidia/deepstream/deepstream/lib/libnvds_nvmultiobjecttracker.so \
            ll-config-file=config/tracker/config_tracker_NvDCF_perf.yml tracker-width=640 tracker-height=384 ! \
  nvinfer config-file-path=config/sgie_facenet.txt ! \
  nvmultistreamtiler rows=1 columns=2 width=1280 height=720 ! \
  nvvideoconvert ! nvdsosd ! fakesink 2>&1 | grep -iE "error|exception|Got EOS"
```

Success: every engine line says `ok`, and the smoke test ends with
`Got EOS from element "pipeline0"` and no `error`/`exception` lines, except
this TensorRT warning, which is expected on this board and harmless:
*"Using an engine plan file across different models of devices is not
recommended and is likely to affect performance or even cause errors."*

## Reporting back

Report which steps ran or were skipped, the `trtexec` result lines
(PASSED/FAILED, Throughput), the verification output, and the temperatures
after the engine builds. Do not commit anything; artifacts are untracked by
design.
