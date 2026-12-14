## v2.8.0 — JPEG 2000 Frame Threading & Resource Safety

### Improvements & Bug Fixes

#### nvJPEG2000 Frame Threading Setup & Allocator Cache
- Prepare system-memory frames and finish FFmpeg frame thread setup before `nvjpeg2kDecode()` in `libavcodec/nvjpeg2kdec.c`. This changes when worker setup can proceed; the controlled version comparison below does not show a repeatable throughput gain for v2.8.0.
- Increase `NVJPEG2K_ALLOC_CACHE_SLOTS` from `16` to `64` and fix potential `size_t` multiplication overflow (`size * 2`) in `nv_dev_malloc()` and `nv_pinned_malloc()` cache matching.

#### Resource Cleanup & Thread-Context Safety
- Extract `free_sysmem_packed()` and release `sysmem_packed_dev` (VRAM) and `sysmem_packed_host` (pinned RAM) whenever switching away from system-memory `XYZ12LE` to `use_hw` or another pixel format.
- Call `av_frame_unref(frame)` in `nvjpeg2k_decode_packet()` `done:` on `ret < 0 && !fallback` so CUDA/host frames allocated before `LaunchKernel()`, `MemcpyDtoHAsync()`, or `StreamSynchronize()` failures are never leaked.
- Propagate `cuda_unusable` across frame-thread worker contexts in `nvjpeg2k_update_thread_context()`.

### Performance Results Correction (2026-12-14)

The original performance figures in this release description could not be reproduced from the archived project results and overstated the gain from v2.8.0. This replacement table comes from a paired run of the published v2.7.0 and v2.8.0 ZIP runtimes, each with its complete 56 DLL set beside the executables. Both used the same `[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` input (`1998×1080`, 12-bit XYZ), NVIDIA GeForce RTX 4070 SUPER with driver `621.47`, and three runs of 240 frames per FFmpeg configuration. The FPS ranges overlap in every row; these results do not establish a repeatable overall throughput improvement for v2.8.0.

| Output | Threads | v2.7.0 median FPS (range) | v2.8.0 median FPS (range) | Change |
|---|---:|---:|---:|---:|
| System memory | 1 | 165.062 (161.725-168.067) | 166.090 (163.154-167.950) | +0.62% |
| System memory | 2 | 158.207 (157.274-158.311) | 156.454 (156.352-157.584) | -1.11% |
| System memory | 4 | 150.849 (150.282-151.134) | 150.849 (149.161-151.995) | 0.00% |
| System memory | 8 | 141.176 (139.616-141.844) | 140.105 (138.329-141.426) | -0.76% |
| System memory | Auto (`threads=0`) | 130.933 (130.577-132.013) | 131.219 (130.648-131.363) | +0.22% |
| CUDA | 1 | 203.908 (200.334-206.009) | 203.908 (202.361-206.009) | 0.00% |
| CUDA | 2 | 337.079 (331.492-343.348) | 330.579 (328.767-337.079) | -1.93% |
| CUDA | 4 | 480.962 (477.137-495.868) | 481.928 (467.836-494.845) | +0.20% |
| CUDA | 8 | 507.400 (493.827-509.554) | 511.727 (503.145-512.821) | +0.85% |
| CUDA | Auto (`threads=0`) | 466.019 (466.019-468.750) | 461.538 (450.281-469.667) | -0.96% |

#### mpv CUDA/D3D11 Playback

The median playback speed for the first 10 seconds, without real-time pacing and using four decoder threads, was:

| Version | Median speed (range) | Change |
|---|---:|---:|
| v2.7.0 | 5.375x (5.251-5.497x) | — |
| v2.8.0 | 5.246x (5.241-5.445x) | -2.40% |

The per-run results are retained under `tests/results/jpeg2000_performance/2.7.0-vs-2.8.0/` in the development workspace.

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
