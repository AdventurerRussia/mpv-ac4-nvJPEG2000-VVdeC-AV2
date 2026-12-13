## v2.8.0 — JPEG 2000 Threading, Memory Cleanup & Performance Improvements

### Improvements & Bug Fixes

#### nvJPEG2000 System-Memory Frame Threading & Allocator Cache
- Move `ff_get_buffer()` (and `ff_thread_finish_setup()`) before `nvjpeg2kDecode()` on the system-memory (`!use_hw`) path in `libavcodec/nvjpeg2kdec.c`, unlocking parallel `FF_THREAD_FRAME` execution instead of serializing worker threads behind `StreamSynchronize()`.
- Increase `NVJPEG2K_ALLOC_CACHE_SLOTS` from `16` to `64` and fix potential `size_t` multiplication overflow (`size * 2`) in `nv_dev_malloc()` and `nv_pinned_malloc()` cache matching.

#### Resource Cleanup & Thread-Context Safety
- Extract `free_sysmem_packed()` and release `sysmem_packed_dev` (VRAM) and `sysmem_packed_host` (pinned RAM) whenever switching away from system-memory `XYZ12LE` to `use_hw` or another pixel format.
- Call `av_frame_unref(frame)` in `nvjpeg2k_decode_packet()` `done:` on `ret < 0 && !fallback` so CUDA/host frames allocated before `LaunchKernel()`, `MemcpyDtoHAsync()`, or `StreamSynchronize()` failures are never leaked.
- Propagate `cuda_unusable` across frame-thread worker contexts in `nvjpeg2k_update_thread_context()`.

### Performance Comparison (v2.7.0 → v2.8.0)

Benchmark stream: `[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` (`1998×1080`, `xyz12le`, 24 fps; `ffmpeg -f null -`; medians of 3 runs on NVIDIA GeForce RTX 4070 SUPER). Demux-only ceiling from storage (`-c:v copy -an`): `518.64 fps` (720 frames).

| Decode Mode | v2.7.0 | v2.8.0 | Change |
|---|---:|---:|---:|
| System-memory (`threads=1`) | 151.44 fps | **174.20 fps** | **+15.0%** |
| System-memory (`default threads`) | 129.76 fps | **160.98 fps** | **+24.1%** |
| System-memory (`threads=4`) | — | **166.51 fps** | — |
| CUDA zero-copy (`threads=1`) | 214.00 fps | **216.95 fps** | +1.4% |
| CUDA zero-copy (`threads=4`) | 438.37 fps | **439.87 fps** | +0.3% |
| CUDA zero-copy (`default threads`) | 478.07 fps | **464.31–481.43 fps** | Storage/MKV demux bound |

### Verification
- Added `tests/test_t56_decoder_bugs.c` (`T56`) covering `FF_THREAD_FRAME` (`thread_count = 4`) mixed GPU/`sw_fallback` transitions and `XYZ12LE` → `YUV420P` → `XYZ12LE` format transitions in both system-memory and CUDA modes.
- Full regression suite (`agent/run_all_tests.ps1`): **48 PASSED, 0 FAILED, 0 SKIPPED** (33 C suites including `T56`, plus 15 integration, differential `T15`, D3D11 interop `T25`/`T31`/`T33`, `T48` CUDA format matrix, and `T54` frame-threading suites), and all `samples/jpeg2000/` media samples verified (`test_samples_nvjpeg.ps1`).

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — Includes v2.8.0 `nvjpeg2kdec.c` fixes (early system-memory `ff_get_buffer`, `free_sysmem_packed()` cleanup, error-path `av_frame_unref()`, `cuda_unusable` thread propagation, and `NVJPEG2K_ALLOC_CACHE_SLOTS=64` with overflow-safe cache matching).

### Component Versions

- **mpv**: v0.42.0-dev-gd62a98e24-dirty
- **FFmpeg**: n9.0.2-6-g0d0654b1-dirty
- **nvJPEG2000**: 0.12.0
- **libplacebo**: v7.387.0
