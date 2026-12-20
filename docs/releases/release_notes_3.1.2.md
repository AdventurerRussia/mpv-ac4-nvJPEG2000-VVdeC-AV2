## v3.1.2 — JPEG 2000 System-Memory Throughput and Low-CPU Synchronization

### Improvements

#### `jpeg2000_nvjpeg` Decoder Performance

- **Two-phase deferred DtoH (`dtoh_mutex`)**: separates GPU decoding (`nvjpeg2kDecode()` + `pack_xyz12` for `XYZ12LE`) from `cuMemcpyDtoHAsync` on system-memory output paths (both `XYZ12LE` and planar formats). Previously, queuing a 13 MB DtoH copy in the same batch as decode caused WDDM Copy Engine serialization across frame-thread workers, capping system-memory decode around 195–207 FPS. Waiting for `Decode` completion before acquiring `dtoh_mutex` for the DtoH transfer lets all workers overlap Tier-1 kernels on the GPU without extra VRAM or output latency.
- **Blocking CUDA event synchronization (`CU_CTX_SCHED_BLOCKING_SYNC` + `CUevent`)**: sets `CU_CTX_SCHED_BLOCKING_SYNC` when creating the decoder's primary context and replaces default stream spin-waiting with a reusable `CU_EVENT_BLOCKING_SYNC | CU_EVENT_DISABLE_TIMING` event. This eliminates 86–96% of host CPU spin-wait time (`utime`) on system-memory decoding.
- **Non-temporal AVX2 streaming copy (`nvjpeg2k_copy_plane_nt`)**: adds an AVX2 `_mm256_stream_si256` + `_mm_sfence()` row copy helper in `libavcodec/nvjpeg2k_pack.h` for the packed `XYZ12LE` system-memory copy path, reducing L3 cache pollution on 13 MB frames (with automatic `memcpy` fallback).
- **Best-fit allocator cache**: updates `nv_dev_malloc` / `nv_pinned_malloc` to round new allocations to 64 KiB (4 KiB below 64 KiB), pick the best-fit cached block, and evict the smallest block when the 64-slot cache is full.
- **Safety**: retains in-flight pinned host buffers alongside decoder state and CUDA DLL references on persistent synchronization failure in `nvjpeg2k_decode_close()`.

#### Performance (RTX 4070 SUPER, driver 621.47)

Measured with `tests/test_t58_performance_ab.ps1` (`3.1.1` vs `3.1.2`) on `M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` (`xyz12le`, 1998×1080, 24 fps), median of 3 runs × 240 frames (min–max in parentheses).

| Output | Threads | 3.1.1 FPS (range) | 3.1.2 FPS (range) | Change | Speedup |
|---|---:|---:|---:|---:|---:|
| System memory | 1 | 168.303 (168.185–171.674) | 175.182 (174.292–176.341) | +4.09% | 1.041x |
| System memory | 2 | 197.857 (197.857–198.183) | 273.349 (272.727–279.070) | +38.15% | 1.382x |
| System memory | 4 | 198.675 (197.044–200.334) | 421.793 (404.040–422.535) | +112.30% | 2.123x |
| System memory | 8 | 194.647 (193.705–205.128) | 435.572 (426.288–436.364) | +123.78% | 2.238x |
| System memory | Auto | 207.254 (204.255–208.514) | 477.137 (435.572–483.871) | +130.22% | 2.302x |
| CUDA | 1 | 207.612 (207.612–211.640) | 212.766 (210.342–212.955) | +2.48% | 1.025x |
| CUDA | 2 | 350.365 (346.320–356.083) | 353.461 (351.391–353.982) | +0.88% | 1.009x |
| CUDA | 4 | 533.333 (526.316–535.714) | 538.117 (532.151–540.541) | +0.90% | 1.009x |
| CUDA | 8 | 591.133 (575.540–592.593) | 588.235 (566.038–589.681) | -0.49% | 0.995x |
| CUDA | Auto | 567.376 (563.380–567.376) | 562.061 (549.199–579.710) | -0.94% | 0.991x |

mpv CUDA/D3D11 playback (first 10 seconds, untimed, 4 decoder threads):

| Version | Median speed (range) | Change |
|---|---:|---:|
| 3.1.1 | 5.430x (5.425–5.486x) | - |
| 3.1.2 | 5.386x (5.298–5.460x) | -0.81% |

CPU time (`utime`, system-memory output, run 1 of 240 frames):

| Threads | 3.1.1 `utime` | 3.1.2 `utime` | Reduction |
|---|---:|---:|---:|
| 1 | 1.406s | 0.203s | -85.6% (6.9x) |
| 2 | 2.188s | 0.219s | -90.0% (10.0x) |
| 4 | 4.375s | 0.156s | -96.4% (28.0x) |
| 8 | 7.859s | 0.438s | -94.4% (17.9x) |

Note: `CU_MEMHOSTALLOC_DEVICEMAP` mapped output (18.8–29.7 FPS) and a separate `d2h_stream` without phase separation (196–200 FPS) were tested and rejected. On `test_12bit_1min_144mbps.mkv` (`gbrp12le`, 120 frames, 4 threads), system-memory decode improved from 82.19 to 85.17 FPS (+3.6%, `utime` 1.141s → 0.922s).

### Bug Fixes

#### NVAPI Power Profile

- Preserve the saved `MaxPerf` policy across the internal restart triggered when `nvapi-power=auto` activates for JPEG 2000 playback.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — deferred DtoH, blocking event sync, non-temporal AVX2 copy, best-fit allocator cache, and sync-failure host-buffer retention.
- `patches/mpv-0.42.0-nvapi-power-profile.patch` — preserve `MaxPerf` across JPEG 2000 process restart.

### Verification

- `T58` A/B performance comparison (`3.1.1` vs `3.1.2`) passed with full DLL runtimes.
- `T23`, `T24`, `T25` (CUDA–D3D11 interop, zero DtoH/CPU-pack), `T45`, `T53` (updated to hook `EventSynchronize` after DtoH), `T56`, `T57` (system-t1=1, system-t4=4, cuda-t4=4 concurrent intervals), and `T59` (SDK 0.12 ABI) passed.
- 24-frame DCP `XYZ12LE` `framemd5` matches byte-for-byte across `t1`, `t4`, and `hwaccel cuda -> xyz12le`.
- `T27` and `T67` patch-chain reconstruction checks passed.

### Component Versions

- **mpv**: v0.42.0-dev-g542483575.
- **FFmpeg**: n9.0.2-9-ge008c40b / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **libplacebo**: v7.387.0.
