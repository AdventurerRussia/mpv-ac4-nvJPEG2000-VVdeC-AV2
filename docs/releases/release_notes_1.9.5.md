## v1.9.5 — Expanded CUDA Zero-Copy Formats, Dedicated CUDA Stream, Memory & Fallback Optimizations

### Improvements

#### Expanded CUDA zero-copy pixel formats (`nvjpeg2kdec.c`)

- Expanded `nvjpeg2k_hw_sw_format(pix_fmt, prec)` from `GBRP12LE` only to all 9 planar formats registered in `libavutil/hwcontext_cuda.c` and supported by `mpv` / `libplacebo`:
  - **8-bit (`prec == 8`)**: `YUV420P`, `YUVA420P`, `YUV422P`, `YUV444P`
  - **10-bit (`prec == 10`)**: `YUV420P10LE`, `YUV422P10LE`, `YUV444P10LE`
  - **12-bit (`prec == 12`)**: `GBRP12LE`
  - **16-bit (`prec == 16`)**: `YUV444P16LE`
- Enforced exact precision-to-container-depth matching (`prec == depth`, `shift == 0`) so non-byte-aligned bit depths (e.g. 9-, 11-, or 14-bit) continue using the system-memory `pack_plane()` shifting path.

#### Dedicated non-blocking CUDA stream (`nvjpeg2kdec.c`, `nvjpeg2k_loader.h`)

- Dynamically loaded `cuStreamCreate`, `cuStreamDestroy_v2`, and `cuStreamSynchronize` from `nvcuda.dll`.
- Replaced default `NULL` stream + global `cuCtxSynchronize()` per-frame stalls with a dedicated `CU_STREAM_NON_BLOCKING` `CUstream` passed to `nvjpeg2kDecode()` and `cuMemcpyDtoHAsync()`, synchronized via `cuStreamSynchronize()` (with graceful fallback to `NULL` stream + `cuCtxSynchronize()` if stream creation or symbols are unavailable).

#### VRAM & pinned host memory optimization (`nvjpeg2kdec.c`)

- Reduced the base `AVHWFramesContext` `initial_pool_size` in `nvjpeg2k_prepare_hw_frames()` from `4` to `2 + extra_hw_frames` (suitable for intra-only JPEG 2000 while still allowing dynamic pool growth via `av_buffer_pool_get()`), and added `-hw_pool_size` (`0` = auto, `1..16` = explicit override).
- Added immediate `free_device_mem(ctx)` cleanup when switching into `use_hw == 1` or sticky software fallback (`force_sw = 1`) inside the active CUDA context, releasing unused `dev_buf` VRAM and `host_buf` pinned RAM.

#### Negotiation caching, stream parsing & multi-threaded software fallback (`nvjpeg2kdec.c`)

- Added `is_jp2_container()` and skipped the redundant `nvjpeg2kStreamParse(..., save_metadata=1)` probe on raw J2K codestreams, calling `StreamParse(..., 0, 0, ...)` directly while preserving `save_metadata=1` + fallback for JP2 containers.
- Cached `ff_get_format()` hardware negotiation across steady-state frames when `sw_pix_fmt`, `width`, `height`, and `avctx->hw_frames_ctx` remain unchanged (invalidated on format/resolution changes and `flush()`).
- Enabled slice-based multi-threading (`FF_THREAD_SLICE`, `thread_count = avctx->thread_count > 1 ? avctx->thread_count : 0`) in `sw_fallback()` instead of hardcoded `thread_count = 1`, preserving synchronous 1-packet-in / 1-frame-out behavior.

### Verification

- Added GPU-free unit and e2e tests `test_t16_mem_cleanup.c`, `test_t17_cuda_stream.c`, `test_t18_hw_pool_size.c`, `test_t19_sw_fallback_threads.c`, `test_t20_get_format_cache.c`, `test_t21_hw_formats.c`, and `test_t22_stream_parse_mode.c`.
- Full regression suite (`agent/run_all_tests.ps1`): `19 passed, 0 failed` (`T01`–`T22`, `test_t14_zero_copy`, and `test_t15_differential` with `20/20` checks).
- Verified all 9 zero-copy formats (`yuv420p`, `yuva420p`, `yuv422p`, `yuv444p`, `yuv420p10le`, `yuv422p10le`, `yuv444p10le`, `gbrp12le`, `yuv444p16le`) on 10-second (`240`-frame) test streams: `240/240` frames byte-exact SHA-256 `framehash` parity against system-memory decode with `0` DtoH/CPU-pack calls on the CUDA instance, and `0` VO/decoder drops in `mpv` (`--vo=gpu-next --gpu-api=opengl --hwdec=nvdec`).

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — expanded CUDA zero-copy formats, non-blocking `CUstream` lifecycle, buffer cleanup, configurable `hw_pool_size`, `ff_get_format()` cache, raw J2K `StreamParse` fast path, and `FF_THREAD_SLICE` software fallback.

### Component Versions

- **mpv**: `v0.42.0-dev`
- **FFmpeg**: `n9.0.2`
- **nvJPEG2000**: `0.12.0.58`
- **VVdeC**: `3.4.0-dev`
- **libdav2d**: bundled AV2 decoder integration
