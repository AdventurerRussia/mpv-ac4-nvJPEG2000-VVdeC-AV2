## v3.1.2 — JPEG 2000 System-Memory Throughput, Low-CPU Sync, and Script/Tooling Hardening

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

#### `scripts/jpeg2000_autotune.lua`

- **Safer cache writes and backup protection (`save_cache`)**: verifies `file:write()` and `file:close()` results before replacing the cache, protects a valid `.bak` file if the main cache is corrupt, and checks `is_file(backup)` before restoring on rename failure.
- **Respect manual `hwdec-threads` overrides**: `restore_override()` now leaves `hwdec-threads` untouched if the user changed it during playback.
- **Stricter `ffprobe` parsing and caching**: passes `-i` explicitly before the input path, validates `codec_name` before caching, and caches only definite non-JPEG 2000 codecs so incomplete/failed `ffprobe` output can recover on the next load.
- **Log filtering & background telemetry**: filters `capture_power_profile_log` to NVAPI-related messages only, updates GPU telemetry / zero-copy / renderer status even while the OSD is hidden, and guards final telemetry sampling on active monitor timer state.
- **Clearer transfer wording**: updates probe transfer status labels to `no DtoH / CPU pack transfers reported` / `cached: no transfers reported`.

#### Build, Environment & Packaging Tooling

- **`agent/env.ps1`**: verifies the real directory identity of `R:` via `GetFinalPathNameByHandleW` instead of only checking marker file existence, preventing accidental use of an unrelated checkout mapped to `R:`.
- **`agent/msys.ps1`**: serializes concurrent MSYS runtime-DLL staging using a named global mutex (`Global\mpv-ac4-msys-runtime-stage`) and tracks `MPV_AC4_MSYS_STAGE_OWNER` so nested wrappers reuse already-staged DLLs without removing the parent's files.
- **`agent/make_release_zip.ps1`**: requires `objdump.exe` explicitly, enumerates staged `.exe`/`.dll` files with `-LiteralPath -Force`, checks `objdump` exit codes, and excludes the Windows system library `AVICAP32.dll` from the bundled `^av` runtime import check.

### Bug Fixes

#### NVAPI Power Profile

- Preserve the saved `MaxPerf` policy across the internal restart triggered when `nvapi-power=auto` activates for JPEG 2000 playback.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — deferred DtoH, blocking event sync, non-temporal AVX2 copy, best-fit allocator cache, and sync-failure host-buffer retention.
- `patches/mpv-0.42.0-nvapi-power-profile.patch` — preserve `MaxPerf` across JPEG 2000 process restart.

### Tests Added & Updated

- Added standalone regressions: `test_cuda_d3d11_faults.{c,ps1}` (9 injected-fault scenarios for `hwdec_cuda_d3d11.c`), `test_environment_guards.ps1`, `test_msys_stage_concurrency.ps1` + `test_msys_stage_stub.c`, `test_release_stage_imports.ps1`, and `test_jpeg2000_autotune.lua`.
- Updated `test_t51_async_failure_sync.c` and `test_t53_close_after_sync_failure.c` to hook `EventSynchronize` after DtoH on the new two-phase sync path.
- Updated `test_release_upload_guard.py` mock `git.cmd` argument matching (`T68`), and extended `test_t27_mpvs_patch_chain.ps1` and `test_t68_release_guards.ps1`.

### Verification

- **Full default regression suite**: 57 passed, 0 failed, 0 skipped.
- **JPEG 2000 sample verification**: 29 passed (25 clean, 4 with expected NLT warnings), 0 failed.
- **Release preflight & payload**: 35/35 preflight checks passed; 55 PE files passed runtime DLL import audit; 76 ZIP payload checks passed.
- **Standalone regressions**: `test_cuda_d3d11_faults.ps1` (9 scenarios), `test_environment_guards.ps1`, `test_msys_stage_concurrency.ps1`, `test_release_stage_imports.ps1`, and `test_jpeg2000_autotune.lua` all passed.
- **`T58` A/B performance comparison (`3.1.1` vs `3.1.2`)**: passed with full DLL runtimes.
- **`T25` (CUDA–D3D11 interop, zero DtoH/CPU-pack)**, **`T57` (system-t1=1, system-t4=4, cuda-t4=4 concurrent intervals)**, **`T59` (SDK 0.12 ABI)**, **`T27`**, and **`T67`** all passed.
- **24-frame DCP `XYZ12LE` `framemd5`**: byte-exact match across `t1`, `t4`, and `hwaccel cuda -> xyz12le`.

### Component Versions

- **mpv**: v0.42.0-dev-g542483575.
- **FFmpeg**: n9.0.2-9-ge008c40b / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **libplacebo**: v7.387.0.
