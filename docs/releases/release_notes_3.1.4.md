## v3.1.4 — Adaptive Low-Latency CUDA Sync & Single-Sync System Output

### Improvements

#### `jpeg2000_nvjpeg` Decoder Performance

- **Adaptive low-latency CUDA synchronization**: removes forced `CU_EVENT_BLOCKING_SYNC` (keeping `CU_EVENT_DISABLE_TIMING`) and switches `cuDevicePrimaryCtxSetFlags` from `CU_CTX_SCHED_BLOCKING_SYNC` to `CU_CTX_SCHED_AUTO` (`0`) when running with up to 4 threads. This eliminates Windows WDDM kernel-mode thread wakeup latency on every frame for the single-threaded and recommended 4-thread playback paths while retaining blocking sync when more than 4 frame threads compete for CPU cores.
- **Single-sync fast path for single-threaded system-memory decoding (`sysmem_single_sync`)**: when frame threading is inactive (`!(active_thread_type & FF_THREAD_FRAME)`), skips the redundant intermediate `cuEventRecord`/`cuEventSynchronize` barrier and uncontended `dtoh_mutex` between `nvjpeg2kDecode`/`pack_xyz12` and `cuMemcpyDtoHAsync`. Both operations are already ordered on the same `CUstream`, so a single final sync per frame drains both decode and PCIe transfer while preserving full error-cleanup draining via `decode_pending`.

#### Performance (RTX 4070 SUPER, driver 621.47)

Measured with `tests/test_t58_performance_ab.ps1` (`3.1.3` vs `3.1.4`) on `M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` (`xyz12le`, 1998×1080, 24 fps), median of 3 interleaved runs × 240 frames (min–max in parentheses).

| Output | Threads | 3.1.3 FPS (range) | 3.1.4 FPS (range) | Change | Speedup |
|---|---:|---:|---:|---:|---:|
| System memory | 1 | 188.383 (178.439–189.873) | 193.548 (190.627–193.861) | +2.74% | 1.027x |
| System memory | 2 | 308.483 (308.087–309.677) | 310.881 (306.905–311.284) | +0.78% | 1.008x |
| System memory | 4 | 458.015 (455.408–461.538) | 465.116 (465.116–466.926) | +1.55% | 1.016x |
| System memory | 8 | 527.473 (522.876–528.634) | 524.017 (513.919–532.151) | -0.66% | 0.993x |
| System memory | Auto | 522.876 (515.021–532.151) | 516.129 (515.021–518.359) | -1.29% | 0.987x |
| CUDA | 1 | 213.333 (212.766–213.713) | 219.178 (218.978–219.178) | +2.74% | 1.027x |
| CUDA | 2 | 355.556 (351.391–356.083) | 357.675 (347.826–359.820) | +0.60% | 1.006x |
| CUDA | 4 | 534.521 (532.151–535.714) | 538.117 (532.151–540.541) | +0.67% | 1.007x |
| CUDA | 8 | 607.595 (601.504–613.811) | 600.000 (586.797–612.245) | -1.25% | 0.987x |
| CUDA | Auto | 579.710 (572.792–595.533) | 574.163 (566.038–576.923) | -0.96% | 0.990x |

mpv CUDA/D3D11 playback (first 10 seconds, untimed, 4 decoder threads):

| Version | Median speed (range) | Change |
|---|---:|---:|
| 3.1.3 | 5.394x (5.349–5.481x) | - |
| 3.1.4 | 5.444x (5.409–5.514x) | +0.93% |

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — adaptive low-latency CUDA sync and single-sync system-memory `t1` path.

### Verification

- **Focused tests (`T17`, `T57`)**: passed (`system-t1: max_concurrent=1`, `system-t4: max_concurrent=4`, `cuda-t4: max_concurrent=4`).
- **Full default regression suite**: verified via `prepare_release.ps1 -Version 3.1.4`.
- **`T58` A/B performance comparison (`3.1.3` vs `3.1.4`)**: passed with full DLL runtimes.

### Component Versions

- **mpv**: v0.42.0-dev-g542483575.
- **FFmpeg**: n9.0.2-11-ga1fe362b / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`00607ca`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.
