## v3.2.8 — JPEG 2000 decoder safety, cleanup, and audit fixes (R15–R20)

### Bug Fixes

#### JPEG 2000 CUDA decoder (`nvjpeg2kdec.c`, `nvjpeg2k_pack.h`)

- **R15 — Checked CUDA helper-module unload on close**: When shutting down, the decoder used to unload its internal CUDA helper modules (`pack_module`, `xyz12_pack_module`, `ya_pack_module`) without checking whether the driver succeeded and without clearing the saved pointers. If an unload failed, `nvcuda.dll` could be unloaded too early and the error was silently lost. `nvjpeg2k_decode_close()` now checks each `cuModuleUnload()` return code, logs failures, records `AVERROR_EXTERNAL` in `close_ret`, sets `retain_cuda_dlls = 1` on error, and clears both the module and kernel pointers on success.
- **R16 — Keep track of failed pinned-pool frees and remaining buffers**: If freeing idle pinned output buffers failed during teardown, both `nvjpeg2k_pinned_frame_pool_free()` and `nvjpeg2k_decode_close()` previously reset `pool->count = 0` and lost track of the unfreed pointers. They now compact the list so failed slots remain tracked. In the `!cleanup_cuda` close path, `retain_cuda_dlls` now also checks `host_buf[]`, `sysmem_packed_dev`, `sysmem_packed_host`, `dev_cache_count`, and `pinned_cache_count` so CUDA DLLs stay loaded while any buffer or cache remains owned.
- **R17 — Fix sticky software fallback after SDK-detected NLT type 3**: When the NVIDIA SDK's `nvjpeg2kStreamGetComponentNLTInfo()` reported an unsupported `NVJPEG2K_NLT_TYPE3` marker that the host pre-scan had missed (for example `Cnlt=65535`), the decoder saved the stream signature without marking `has_nlt3`. As a result, a later ordinary frame with the same dimensions and bit depth could falsely stay stuck on software decoding. The decoder now sets `sig.has_nlt3 = 1` and updates `sig.nlt_type_mask`.
- **R18 — Accurate transfer counter and first-error preservation**: The `sysmem_zc_planar_frames` counter used to be incremented before the GPU-to-host copy and synchronization finished, so failed transfers inflated the count. It now increments only after `cuMemcpyDtoHAsync()` and synchronization succeed. In the `done:` sticky-fallback cleanup path, `ret` now keeps the first cleanup error (`ret = ret < 0 ? ret : cleanup_ret`) instead of overwriting it with a later one.
- **R19 — Keep external CUDA device alive for outlived pinned frames**: When the decoder borrows an external CUDA context from FFmpeg or mpv (`avctx->hw_device_ctx` or `hw_frames_ctx->device_ref`), the pinned frame pool did not hold its own reference to that device. If the caller freed the device before releasing an already-decoded frame, `cuMemFreeHost()` could fail and leak memory. `NVJPEG2KPinnedFramePool` now retains an `AVBufferRef` reference until pool teardown.
- **R20 — Validate packing helper inputs and strides**: The plane and `XYZ12LE` packing helpers previously assumed valid pointers, strides, and precisions, and `nvjpeg2k_pack_mask()` had undefined behavior for `prec <= 0`. `nvjpeg2k_pack_mask()` now guards `prec <= 0`, both `nvjpeg2k_pack_plane_data_nofence()` and `nvjpeg2k_pack_xyz12le()` validate non-null pointers, non-zero dimensions, `bpp`/`dst_b`, `prec` (`1..16`), non-negative and sufficient `dst_stride`/source pitches, and `SIZE_MAX` row-offset overflow, and `pack_frame()` now propagates `nvjpeg2k_pack_xyz12le()` errors.

### Test Harness Improvements

- `tests/test_t58_performance_ab.ps1` now defaults to the DCP fixture (`M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv`, encoded with Unicode escapes for PowerShell 5.1 safety), `Frames = 480`, and `Runs = 5` to reduce short-window jitter.
- Added `tests/test_t83_audit_328.c` (T83) covering R15–R20 (`0/12` passing before the fixes, `12/12` passing after).

### T58 DCP performance: 3.2.7 versus 3.2.8

Input: `M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` on NVIDIA GeForce RTX 4070 SUPER (driver `621.47`). Decoder medians are from 5 runs of 480 frames; mpv playback medians are from 5 runs of the first 10 seconds at 4 decoder threads.

| Output | Threads | 3.2.7 FPS (range) | 3.2.8 FPS (range) | Change | Speedup |
|---|---:|---:|---:|---:|---:|
| System memory | 1 | 206.363 (206.186–206.629) | 206.274 (201.765–206.897) | -0.04% | 1.000x |
| System memory | 2 | 332.180 (331.492–334.728) | 333.102 (331.492–334.962) | +0.28% | 1.003x |
| System memory | 4 | 483.384 (477.137–485.339) | 477.137 (475.248–484.359) | -1.29% | 0.987x |
| System memory | 8 | 507.937 (501.044–516.129) | 511.182 (503.145–516.685) | +0.64% | 1.006x |
| System memory | Auto | 550.459 (539.326–563.380) | 561.404 (545.455–566.038) | +1.99% | 1.020x |
| CUDA | 1 | 229.446 (212.955–230.326) | 229.885 (225.352–230.216) | +0.19% | 1.002x |
| CUDA | 2 | 372.382 (371.517–378.251) | 368.947 (362.264–375.000) | -0.92% | 0.991x |
| CUDA | 4 | 529.801 (518.919–530.973) | 530.973 (510.096–538.117) | +0.22% | 1.002x |
| CUDA | 8 | 586.081 (582.524–593.325) | 581.114 (579.011–588.235) | -0.85% | 0.992x |
| CUDA | Auto | 588.235 (572.792–591.133) | 588.957 (583.232–590.406) | +0.12% | 1.001x |

#### mpv CUDA/D3D11 playback

| Version | Median speed (range) | Change |
|---|---:|---:|
| 3.2.7 | 5.422x (5.398–5.497x) | — |
| 3.2.8 | 5.440x (5.388–5.485x) | +0.33% |

An initial 240-frame × 3-run T58 pass showed noisy `system auto` variance (`-7.26%` median, `0.440–0.492s` wall time). A follow-up 1200-frame × 5-run control check confirmed parity (`system t4`: `463.50 → 464.22` FPS, `+0.16%`; `system t8`: `463.86 → 461.18` FPS, `-0.58%`; `system auto`: `532.15 → 533.10` FPS, `+0.18%`), and the updated 480-frame × 5-run T58 run above showed `+1.99%` on `system auto`.

### Verification

- `tests/test_t83_audit_328.c` (T83): `0/12` before fixes, `12/12` after.
- Targeted decoder regressions `T23,T69,T70,T75,T76,T78,T83`: 7 passed, 0 failed, 0 skipped.
- `agent/check_release_decoder.ps1`: PASS (0 fault-injection markers across 144 runtime/source/patch files).
- Full release verification and packaging completed via `agent/prepare_release.ps1 -Version 3.2.8` (`69 PASSED, 0 FAILED, 0 SKIPPED`, 110.03s; 36/36 preflight checks; 55 PE imports resolved).

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — v3.2.8 audit fixes (`R15–R20`).

### Component Versions

- **mpv**: v0.42.0-dev-g1df7813ca.
- **FFmpeg**: n9.0.2-19-gb0af7e77 / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`87e001a`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.
