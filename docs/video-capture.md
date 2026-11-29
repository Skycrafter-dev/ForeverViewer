# Offline video capture

`foreverviewer --video OUT.mp4 REPLAY` renders a replay fully offline — no
window, no display server — and writes a video file through an ffmpeg
subprocess. Everything is deterministic: the same replay and options produce
bit-identical output.

## Usage

```
foreverviewer [--video PATH] [--video-fps N] [--video-codec mp4|webm]
              [--video-frames-dir DIR]
              [--video-encoder auto|nvenc|vaapi|qsv|amf|libx264]
              [--width W --height H] REPLAY
```

- `--video PATH` — output file. The extension must match the codec
  (`.mp4`/`.webm`), or pass `--video-codec` explicitly. Mutually exclusive
  with `--capture`.
- `--video-fps N` — output frame rate, 1–1000, default 60.
- `--video-codec mp4|webm` — H.264/CRF 18 (default) or VP9/CRF 30.
- `--video-frames-dir DIR` — additionally dump every frame as a PPM
  (debugging/frame-level comparisons; one ~`W*H*3`-byte file per frame).
- `--video-encoder auto|nvenc|vaapi|qsv|amf|libx264` — encoder choice for
  MP4 output, default `auto` (see [Encoders](#encoders)). WebM always uses
  software `libvpx-vp9`.
- `--width/--height` — output resolution (defaults come from the installed
  TMUF display config). Dimensions must be even (yuv420p).

The video covers the prestart countdown, the full race, and a 1500 ms hold
after the finish, matching the interactive viewer's timeline.

Exit codes: `0` success, `2` usage error, `11` simulation failure,
`12` render/encode failure.

## Requirements

- The `ffmpeg` binary on `PATH` (runtime dependency only; nothing is
  linked for encoding). Override with `FOREVERVIEWER_FFMPEG=/path/to/ffmpeg`.
- Extra encoder arguments: `FOREVERVIEWER_VIDEO_FFMPEG_EXTRA="-threads 2"`.
  x264 picks a thread count from the available CPUs, and different thread
  counts produce different (equally valid) bitstreams — so pin `-threads`
  when comparing renders across machines or CPU-affinity conditions. Same-
  condition runs are identical without it.
- A GL 3.3-capable EGL implementation. GPU or CPU both work:
  - GPU (default): any EGL vendor providing the surfaceless platform.
  - CPU (Mesa llvmpipe, no GPU needed):
    ```
    __EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/50_mesa.json \
    LIBGL_ALWAYS_SOFTWARE=1 foreverviewer --video out.mp4 REPLAY
    ```
    On GPU-less systems Mesa is the only vendor and no override is needed.
  - No display server is required in either case (runs with `DISPLAY` and
    `WAYLAND_DISPLAY` unset; no Xvfb).

## Encoders

MP4 export selects an encoder automatically. Before writing the output,
each candidate is verified by a *probe* — a real four-frame encode of the
exact pipeline into ffmpeg's null muxer — and the first candidate that
succeeds is used. Probing is the only reliable test: an encoder listed by
`ffmpeg -encoders` can still lack a driver or usable device at runtime.
Probe failures are printed (`video encoder: <name> (<reason>)`) as the
chain falls through.

Candidate order on Linux:

1. `h264_nvenc` (NVIDIA; requires the proprietary driver)
2. `h264_vaapi` with `-vaapi_device`, one candidate per
   `/dev/dri/renderD*` node (AMD and Intel; requires the VA-API driver for
   the GPU: `libva-mesa-driver`/`mesa-va-drivers` for AMD,
   `intel-media-driver` for Intel)
3. `h264_qsv` (Intel Quick Sync fast path)
4. `libx264` (software; present in every ffmpeg build)

On Windows the order is `h264_nvenc` → `h264_amf` → `h264_qsv` →
`libx264`. If every candidate fails (for example no `ffmpeg` on `PATH`),
the export fails with exit code 12 and one log line per candidate.

Force a specific encoder with `--video-encoder` or
`FOREVERVIEWER_VIDEO_ENCODER` (the flag wins). Forced encoders skip
probing and **never fall back**: a failing forced encoder fails the export
rather than silently switching codecs. Accepted names: `auto`, `nvenc`,
`vaapi`, `qsv`, `amf`, `libx264` (plus full names like `h264_nvenc`).
Hardware encoders run at constant QP 18, matching the software CRF 18
anchor in rough visual quality.

Because the encoder choice changes the bitstream, pin it for
reproducibility comparisons: `--video-encoder libx264` renders are
byte-identical to the historical fixed-libx264 output, while `auto` can
pick different encoders on different machines (or after a driver change).

## Determinism contract

- The frame timeline is anchored at race start in integer microseconds
  (prestart is negative time); nothing accumulates floating-point drift.
- The simulation stays on its native 10 ms ticks regardless of video fps;
  frames between ticks use the same presentation interpolation as the
  interactive viewer, and state observation happens per tick so particles and
  HUD accumulation are independent of the output frame rate.
- Every visual animation clock — water, cloud weather, sub-visual material
  functions, vehicle flares, looping video textures — derives from
  presentation time in video mode (`GlRenderer::SetAnimationClock`).
- `--capture` also derives its animation clocks from `--capture-ms`, so
  single-frame captures are reproducible run to run (water and sign phases
  do not depend on asset-load wall time).

Documented differences vs the interactive window:

- Clouds and looping video textures are static during the countdown (their
  clocks are pinned to race start) and advance with race time afterwards.
- The race camera integrates one update per output frame; at 60 fps this
  matches native cadence, at other frame rates the integration granularity
  differs slightly from real-time playback.
- Per-frame HUD smoothing (speed/distance ramp) accumulates across video
  frames exactly as it does live, so a video frame can differ from a
  first-frame `--capture` at the same timestamp by small amounts.

## Measured throughput

29-second A01 replay (RTX 5060, Ryzen, ffmpeg n9.0, CRF 18):

| Path | Resolution/fps | Frames | Wall time | Rate |
|---|---|---|---|---|
| GPU (NVIDIA surfaceless EGL) | 640×480 @ 60 | 1720 | 239 s | 7.2 f/s |
| GPU (NVIDIA surfaceless EGL) | 1280×720 @ 30 | 861 | 120 s | 7.2 f/s |
| GPU (NVIDIA surfaceless EGL) | 320×240 @ 2 | 59 | 9 s | 6.3 f/s |
| CPU (Mesa llvmpipe) | 320×240 @ 2 | 59 | 72 s | 0.8 f/s |

The per-frame cost is dominated by CPU-side renderer work (identical at 480p
and 720p); lowering the output fps renders fewer frames and finishes
proportionally faster. Budget roughly 4 minutes per 30 s of replay at 480p60
on the GPU path, and expect well below realtime on llvmpipe.

## Verification recipe

```bash
# determinism: two renders with a pinned encoder must be bit-identical
foreverviewer --video-encoder libx264 --video a.mp4 REPLAY && \
foreverviewer --video-encoder libx264 --video b.mp4 REPLAY
cmp a.mp4 b.mp4

# frame-level: dump frames and compare against a single-frame capture at the
# same race time (60 fps: frame k is at race ms k*1000/60 - prestart_ms)
FOREVERVIEWER_NO_FLARES=1 foreverviewer --video x.mp4 --video-frames-dir d REPLAY
FOREVERVIEWER_NO_FLARES=1 foreverviewer --capture ref.ppm --capture-ms 400 REPLAY
cmp d/frame_000180.ppm ref.ppm   # small diffs expected: camera cadence + HUD ramp
```
