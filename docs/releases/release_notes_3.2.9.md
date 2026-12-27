## v3.2.9 — JPEG 2000 decoder safety and reliability fixes (R21–R25)

### Bug Fixes

#### JPEG 2000 CUDA decoder (`nvjpeg2kdec.c`)

- **R21 — Skip pinned frame pool when GPU ownership cannot be kept**: When creating its reusable pinned-memory pool for decoded frames, the decoder previously kept going even if loading `nvcuda.dll` failed, retaining the CUDA primary context failed (or its release function was missing), or an external `hw_device_ctx` reference was missing. An already-decoded frame could later try to free memory through an unloaded DLL or a released CUDA context and crash. If DLL or context ownership cannot be retained, the decoder now cleans up and falls back to normal system-memory frames.
- **R22 — Validate buffer bounds and strides when scaling pixel values**: When expanding bit depth to fill the output container (for example, 10-bit or 12-bit samples into 16-bit), the normalized branch of `pack_plane()` previously skipped checks for null pointers, empty dimensions, invalid bit depths, negative or too-small row strides, and integer overflow, and read/wrote 16-bit values with raw pointer casts that assume alignment. It now checks all inputs up front and uses alignment-safe `AV_RL16`/`AV_WL16` helpers.
- **R23 — Save real component precision and sign before rejecting a stream**: When the NVIDIA SDK reported an unsupported component layout (such as signed samples or mismatched bit depths across channels), the decoder saved the stream's "unsupported" signature before copying the real precision and sign values returned by the SDK. If the quick header pre-scan had missed them, a later normal frame with the same resolution could falsely stay stuck on software decoding. Those fields are now copied before checking components.
- **R24 — Count GPU-to-CPU copies only after they succeed**: On both the direct pinned-memory and staged system-memory output paths, the decoder updated its copy count and byte counters before the asynchronous copy and synchronization finished. A failed copy or sync left inflated numbers in the transfer stats. Both paths now update the counters only after the transfer completes successfully.
- **R25 — Guard JP2 box cursor bounds and reject broken `cdef` boxes**: Searching inside a JP2 container could underflow if the starting cursor was past the end of the buffer, and a truncated `cdef` channel-definition box (shorter than 2 bytes) was silently ignored instead of switching to the software decoder. Both cases are now handled safely.

### T58 DCP performance: 3.2.8 versus 3.2.9

Input: `M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` on NVIDIA GeForce RTX 4070 SUPER (driver `621.47`). Decoder medians are from 5 runs of 480 frames; mpv playback medians are from 5 runs of the first 10 seconds at 4 decoder threads.

| Output | Threads | 3.2.8 FPS (range) | 3.2.9 FPS (range) | Change | Speedup |
|---|---:|---:|---:|---:|---:|
| System memory | 1 | 195.998 (194.411–203.908) | 202.960 (198.020–206.009) | +3.55% | 1.036x |
| System memory | 2 | 328.767 (324.324–332.410) | 329.444 (326.975–331.034) | +0.21% | 1.002x |
| System memory | 4 | 474.777 (474.308–480.962) | 477.137 (474.308–482.897) | +0.50% | 1.005x |
| System memory | 8 | 507.937 (499.480–520.043) | 506.864 (501.044–508.475) | -0.21% | 0.998x |
| System memory | Auto | 554.273 (539.326–568.720) | 562.720 (535.714–571.429) | +1.52% | 1.015x |
| CUDA | 1 | 228.571 (227.812–229.008) | 228.571 (224.299–229.775) | 0.00% | 1.000x |
| CUDA | 2 | 371.230 (368.947–374.415) | 370.943 (366.133–376.471) | -0.08% | 0.999x |
| CUDA | 4 | 503.145 (485.830–510.096) | 504.732 (494.336–510.638) | +0.32% | 1.003x |
| CUDA | 8 | 567.376 (551.091–574.163) | 572.792 (566.038–576.923) | +0.95% | 1.010x |
| CUDA | Auto | 580.411 (570.071–583.942) | 575.540 (574.163–581.818) | -0.84% | 0.992x |

#### mpv CUDA/D3D11 playback

| Version | Median speed (range) | Change |
|---|---:|---:|
| 3.2.8 | 5.340x (5.322–5.360x) | — |
| 3.2.9 | 5.336x (5.314–5.447x) | -0.07% |

No performance regression was observed across system-memory decoding (`-0.21%` to `+3.55%`), CUDA decoding (`-0.84%` to `+0.95%`), or mpv CUDA/D3D11 playback (`-0.07%`).

### Verification

- `tests/test_t84_audit_329.c` (T84): `0/9` passing before fixes, `9/9` passing after.
- Behavioral R25 parser proof (`find_jp2_box_next` out-of-range cursor/null args + truncated `cdef` box): `exit=1` (`FAIL truncated cdef bad=0`) on `HEAD`, `exit=0` (`PASS`) after fix.
- Targeted decoder regressions `T23,T69,T70,T75,T76,T78,T83,T84`: **8 PASSED, 0 FAILED, 0 SKIPPED** (`27.42s`), including live GPU `T78` (`6` frames matched native output, pinned planar output active, CPU pack calls=`0`).
- `agent/check_release_decoder.ps1`: PASS (0 fault-injection markers across 144 runtime/source/patch files).
- Full release verification and packaging completed via `agent/prepare_release.ps1 -Version 3.2.9` (`70 PASSED, 0 FAILED, 0 SKIPPED`, 114.47s; 36/36 preflight checks; 55 PE imports resolved).

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — v3.2.9 audit fixes (`R21–R25`).

### Component Versions

- **mpv**: v0.42.0-dev-g1df7813ca.
- **FFmpeg**: n9.0.2-20-gaa284307 / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`87e001a`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.
