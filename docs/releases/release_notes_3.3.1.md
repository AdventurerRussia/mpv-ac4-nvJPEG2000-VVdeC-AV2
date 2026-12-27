## v3.3.1 — JPEG 2000 decoder allocator, teardown, and packing fixes (R31–R33)

### Bug Fixes

#### JPEG 2000 CUDA decoder (`nvjpeg2kdec.c`, `nvjpeg2k_pack.h`)

- **R31 — Keep tracking failed GPU and pinned memory frees when the allocator cache is full**: When nvJPEG2000's custom allocator cache reached all 64 slots and a `cuMemFree` or `cuMemFreeHost` call failed (either freeing a block directly or evicting the smallest cached block), `nv_dev_free()` and `nv_pinned_free()` returned an error to nvJPEG2000 without saving the unfreed pointer. Because nvJPEG2000 v0.12 finishes destroying its state and drops the pointer after reporting `NVJPEG2K_STATUS_ALLOCATOR_FAILURE`, that memory could never be retried or released later. Both callbacks and `retain_failed_*()` now spill unfreed blocks into dedicated overflow tracking arrays (`dev_failed` / `pinned_failed`) that `free_device_cache()` and `free_pinned_cache()` retry during cleanup and close.
- **R32 — Report teardown failures and retain ownership when CUDA cleanup is skipped on close**: If entering the CUDA context or synchronizing the stream failed during `nvjpeg2k_decode_close()`, the decoder skipped destroying its GPU objects and forced the shared pinned frame pool into error-retention mode, yet still returned `0` (success) and did not include the retained pool or overflow free-tracking arrays in its DLL-retention check. It now checks `dev_failed_count`, `pinned_failed_count`, and `retained_pool`, and records `AVERROR_EXTERNAL` in `close_ret` whenever resources must be retained until process teardown.
- **R33 — Reject out-of-range destination bit depths in plane packing**: `nvjpeg2k_pack_plane_data_nofence()` validated sample precision (`prec`) but did not validate `depth`, allowing values below `1`, above `8` for 8-bit outputs, or above `16` for 16-bit outputs to pass through and silently shift out or truncate sample bits. It now enforces `1 <= depth <= dst_b * 8`.

### T58 DCP performance: 3.3.0 versus 3.3.1

Input: `M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` on NVIDIA GeForce RTX 4070 SUPER (driver `621.47`). Decoder medians are from 5 runs of 480 frames; mpv playback medians are from 5 runs of the first 10 seconds at 4 decoder threads.

| Output | Threads | 3.3.0 FPS (range) | 3.3.1 FPS (range) | Change | Speedup |
|---|---:|---:|---:|---:|---:|
| System memory | 1 | 201.258 (198.675–202.703) | 203.046 (199.005–203.390) | +0.89% | 1.009x |
| System memory | 2 | 325.424 (324.763–330.579) | 326.087 (322.364–328.093) | +0.20% | 1.002x |
| System memory | 4 | 475.248 (463.768–485.339) | 474.308 (464.217–487.310) | -0.20% | 0.998x |
| System memory | 8 | 494.845 (487.310–511.182) | 483.871 (312.094–505.263) | -2.22% | 0.978x |
| System memory | Auto | 532.741 (521.739–551.091) | 526.316 (505.263–543.601) | -1.21% | 0.988x |
| CUDA | 1 | 224.824 (223.048–225.882) | 224.404 (223.152–226.736) | -0.19% | 0.998x |
| CUDA | 2 | 359.551 (358.476–373.250) | 371.230 (367.816–375.587) | +3.25% | 1.032x |
| CUDA | 4 | 526.316 (519.481–531.561) | 528.634 (509.014–533.927) | +0.44% | 1.004x |
| CUDA | 8 | 586.081 (574.163–591.862) | 580.411 (576.230–586.797) | -0.97% | 0.990x |
| CUDA | Auto | 582.524 (555.556–586.081) | 581.114 (563.380–583.942) | -0.24% | 0.998x |

#### mpv CUDA/D3D11 playback

| Version | Median speed (range) | Change |
|---|---:|---:|
| 3.3.0 | 5.335x (5.303–5.432x) | — |
| 3.3.1 | 5.393x (5.334–5.413x) | +1.09% |

No meaningful performance regression was observed across system-memory decoding (`-2.22%` to `+0.89%`, with one host jitter outlier at 8 threads: `312.094` FPS), CUDA decoding (`-0.97%` to `+3.25%`), or mpv CUDA/D3D11 playback (`+1.09%`).

### Verification

- `tests/test_t87_audit_331.c` (T87): `1/10` passing before fixes, `10/10` passing after.
- Targeted decoder regressions `T23,T69,T70,T75,T76,T78,T83,T84,T85,T87`: **10 PASSED, 0 FAILED, 0 SKIPPED** (`29.83s`).
- `agent/check_release_decoder.ps1`: PASS (0 fault-injection markers).
- Full release verification and packaging completed via `agent/prepare_release.ps1 -Version 3.3.1` (`73 PASSED, 0 FAILED, 0 SKIPPED`, 120.7s; 36/36 preflight checks; 55 PE imports resolved; archive `MPV-AC4-nvJPEG2000-Windows-3.3.1-x64.zip`, `80,679,188` bytes, SHA-256 `19FDF8722D39FECFEB0C06ED0CEEA0389C1276FB6220DB09DEE3B3BBC122E5BE`).

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — v3.3.1 audit fixes (`R31–R33`).

### Component Versions

- **mpv**: v0.42.0-dev-g707ed22d1.
- **FFmpeg**: n9.0.2-22-g5458762c / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`87e001a`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.
