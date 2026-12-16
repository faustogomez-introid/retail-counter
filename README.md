# retail-counter

A DeepStream app built from scratch, one step at a time. Current state is
**step 0**: open a saved H.264 video, decode it on the NVDEC hardware block,
and display it. No inference yet.

## Pipeline (step 0)

```
filesrc ! h264parse ! nvv4l2decoder ! nvvideoconvert ! nv3dsink
```

| element | factory | role |
|---|---|---|
| `filesrc` | `filesrc` | read the file (host/CPU side) |
| `h264parse` | `h264parse` | split the raw elementary stream into NAL units (CPU) |
| `nvv4l2decoder` | `nvv4l2decoder` | hardware decode into NVMM GPU memory |
| `nvvideoconvert` | `nvvideoconvert` | NV12 -> RGBA, stays in GPU memory |
| `nv3dsink` | `nv3dsink` | render on a Jetson's integrated GPU (or `nveglglessink` on a dGPU box) |

This already covers most of "what do I need to link": the DeepStream headers
(`<...>/sources/includes`), the CUDA toolkit, and the DeepStream libs with the
`-Wl,-rpath` needed so the loader finds them at runtime. See the Makefile.

## Build

```bash
make
```

(One 20-line C file; `gcc` is all that's needed. `clangd` in your editor is
separate - generate `compile_commands.json` with `bear -- make` so it has the
same include paths.)

## Run

The display sink needs an EGL display, so set your Jetson's local X session
(plain `ssh` has no `DISPLAY`):

```bash
export DISPLAY=:1
export XAUTHORITY=/run/user/1000/gdm/Xauthority
./retail-counter media/sample_720p.h264
```

`media/sample_720p.h264` is checked in, so the project runs standalone with no
dependency on the DeepStream install's sample streams. Drop your own videos in
`media/` next to it.

## Roadmap

1. **step 0 (here)** - file in, video out.
2. add `nvstreammux` + `nvinfer` + `nvdsosd` - detect people (muxer needed the
   moment inference appears, because `nvinfer` runs on batches).
3. add a pad probe - count people per frame.
4. add `nvtracker` - stable per-object IDs, so dwell time = exit - entry.
5. polygons (ROIs) - only count objects whose bbox center is inside.
6. multiple sources - `batch-size = N` + `nvmultistreamtiler`, account per
   `frame_meta->source_id`.
7. cameras - swap the source for `uridecodebin` (rtsp) / `v4l2src` (USB) /
   `nvarguscamerasrc` (CSI).
8. sink the counts to CSV / a database.
