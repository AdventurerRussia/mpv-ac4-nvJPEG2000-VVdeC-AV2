## v3.3.0 — JPEG 2000 decoder and CUDA–D3D11 interop audit fixes (R26–R30, C4–C6)

### Bug Fixes

#### JPEG 2000 CUDA decoder (`nvjpeg2kdec.c`, `nvjpeg2k_pack.h`)

- **R26 — Report retained pinned-pool failures on close and keep the first cleanup error**: When closing the decoder after an earlier pinned-memory free or asynchronous transfer failure had already put the shared pinned frame pool into error-retention mode, `nvjpeg2k_decode_close()` skipped freeing the pool without recording a failure. It could return success and drop its own CUDA DLL and primary-context references even though the pool still retained unfreed memory. It now flags the retention error in `close_ret` and sets `retain_cuda_dlls = 1`, and preserves the first error code if `free_device_mem()` also fails.
- **R27 — Avoid poisoning shared thread state when sticky fallback cleanup fails**: During a sticky software fallback, if freeing decoder-owned device buffers or allocator caches failed, the `done:` path canceled the fallback and returned an error, yet still called `nvjpeg2k_thread_state_mark_unsupported()` unconditionally. That could force later unrelated frames onto software decoding after a failed cleanup. The call is now guarded by `if (sticky)`.
- **R28 — Prevent duplicate ICC profiles after software fallback**: When the native `jpeg2000` fallback decoder had already attached an `AV_FRAME_DATA_ICC_PROFILE` side-data entry to a frame, `attach_jp2_icc_profile()` appended a second copy unconditionally. It now checks whether an ICC profile is already attached and leaves it in place.
- **R29 — Validate pinned-pool allocation size and clear reused output frames**: `nvjpeg2k_pinned_frame_alloc()` did not reject zero-byte or over-`INT_MAX` requests before casting `size` to `int` for `av_buffer_create()`, and the direct pinned `XYZ12LE` output path did not call `av_frame_unref(frame)` before writing `frame->buf[0]`. Both checks are now enforced.
- **R30 — Guard fast-copy path when element sizes differ**: In `nvjpeg2k_pack_plane_data_nofence()`, the `shift == 0` fast copy did not check `bpp == dst_b`. Calling it with mismatched source and destination element sizes could perform a raw byte copy with out-of-bounds reads and garbled samples. The fast copy now requires `shift == 0 && bpp == dst_b`.

#### CUDA–D3D11 interop (`hwdec_cuda.c`, `hwdec_cuda_d3d11.c`)

- **C4 — Check all required CUDA driver symbols during D3D11 init**: `cuda_d3d11_init()` checked the six graphics interop functions but did not check `cuDeviceGet`, `cuCtxCreate`, `cuMemcpy2DAsync`, or `cuStreamSynchronize` before calling them. Missing symbols could crash the player instead of failing cleanly and falling back to another backend. All four symbols are now verified up front, and `p->display_ctx` is cleared if `cuCtxCreate()` fails.
- **C5 — Clean up partial GPU allocations when mapper setup fails**: `prepare_xyz12_to_rgba64()` left the loaded CUDA module (and kernel handle) set if `cuModuleGetFunction()` or `cuMemAlloc()` failed, and `cuda_ext_d3d11_init()` did not release a newly wrapped `mapper->tex[n]` texture on `error_device:` if CUDA registration failed. Both error paths now immediately release and clear those resources.
- **C6 — Validate dimensions, handles, and strides before mapping**: In `mapper_map()`, the `XYZ12` path now rejects missing source frames, non-positive dimensions, null kernel/array handles, and `dst_pitch * height` multiplication overflow; the non-`XYZ12` path now rejects missing frame/plane/texture/array handles, non-positive dimensions, overflow, and negative or too-small source strides (which previously wrapped to huge `size_t` values when passed as `srcPitch`). Failed checks unmap the D3D11 resource via `ext_signal` before returning an error.

### T58 DCP performance: 3.2.9 versus 3.3.0

Input: `M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` on NVIDIA GeForce RTX 4070 SUPER (driver `621.47`). Decoder medians are from 5 runs of 480 frames; mpv playback medians are from 5 runs of the first 10 seconds at 4 decoder threads.

| Output | Threads | 3.2.9 FPS (range) | 3.3.0 FPS (range) | Change | Speedup |
|---|---:|---:|---:|---:|---:|
| System memory | 1 | 206.097 (204.778–206.629) | 206.452 (200.669–206.986) | +0.17% | 1.002x |
| System memory | 2 | 331.721 (331.034–334.728) | 332.410 (330.351–333.797) | +0.21% | 1.002x |
| System memory | 4 | 481.444 (478.088–490.798) | 484.359 (480.480–487.805) | +0.61% | 1.006x |
| System memory | 8 | 511.182 (504.202–514.469) | 507.400 (498.960–517.241) | -0.74% | 0.993x |
| System memory | Auto | 560.748 (556.845–569.395) | 560.093 (544.835–566.706) | -0.12% | 0.999x |
| CUDA | 1 | 229.336 (227.273–229.885) | 229.008 (227.058–229.665) | -0.14% | 0.999x |
| CUDA | 2 | 376.176 (372.382–377.358) | 375.000 (374.123–376.176) | -0.31% | 0.997x |
| CUDA | 4 | 524.590 (522.307–532.151) | 528.053 (524.590–531.561) | +0.66% | 1.007x |
| CUDA | 8 | 586.081 (581.818–588.957) | 587.515 (581.114–588.957) | +0.24% | 1.002x |
| CUDA | Auto | 584.653 (577.617–586.797) | 581.818 (574.850–592.593) | -0.48% | 0.995x |

#### mpv CUDA/D3D11 playback

| Version | Median speed (range) | Change |
|---|---:|---:|
| 3.2.9 | 5.414x (5.327–5.441x) | — |
| 3.3.0 | 5.426x (5.389–5.489x) | +0.22% |

No performance regression was observed across system-memory decoding (`-0.74%` to `+0.61%`), CUDA decoding (`-0.48%` to `+0.66%`), or mpv CUDA/D3D11 playback (`+0.22%`).

### Verification

- `tests/test_t85_audit_330.c` (T85): `0/8` passing before fixes (with GCC `-Warray-bounds` confirming R30b out-of-bounds `memcpy`), `8/8` passing after.
- `tests/test_t86_cuda_d3d11_audit_330.ps1` / `.c` (T86): crashed on `C4a`/`C4b` before fixes (exit `2816`), `9/9` passing after.
- Existing CUDA–D3D11 checks `T31` and `T71`: **0 failures** (`9/9` on T71, `11/11` on T31).
- `tests/j2k_parser_fuzz.c` updated with `av_frame_get_side_data()` stub for R28; `T60` passed 200,000 deterministic mutations (`memory-check mode: none`).
- `agent/check_release_decoder.ps1`: PASS (0 fault-injection markers across 144 runtime/source/patch files).
- Full release verification and packaging completed via `agent/prepare_release.ps1 -Version 3.3.0` (`72 PASSED, 0 FAILED, 0 SKIPPED`, 110.03s; 36/36 preflight checks; 55 PE imports resolved; archive `MPV-AC4-nvJPEG2000-Windows-3.3.0-x64.zip`, `80,679,356` bytes, SHA-256 `2F0FB2F946141AF746FDF90312F9BEA17292A5E623FDF04D64288E0512A4A39D`).

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — v3.3.0 audit fixes (`R26–R30`).
- `patches/mpv-0.42.0-cuda-d3d11-interop.patch` — v3.3.0 audit fixes (`C4–C6`).

### Component Versions

- **mpv**: v0.42.0-dev-g707ed22d1.
- **FFmpeg**: n9.0.2-21-gbb03844e / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`87e001a`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.
