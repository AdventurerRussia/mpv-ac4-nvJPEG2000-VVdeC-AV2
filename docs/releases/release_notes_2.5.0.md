## v2.5.0 — JPEG 2000 Decoder Recovery Hardening

### Bug Fixes

#### CUDA Decode and Cleanup

- Synchronize asynchronous nvJPEG2000 work on decoder error paths before decoder state can be reused or software fallback begins.
- Quarantine a CUDA decoder instance and use software decoding if synchronization fails. Retry synchronization during close before destroying NVIDIA state.
- Retry CUDA context entry once during close. If safe cleanup still cannot be established, retain CUDA resources and DLL references until process teardown.

#### Stream Fallback and JP2 Metadata

- Include JPEG 2000 NLT marker types in the sticky software-fallback signature so an unsupported NLT stream does not suppress a later CUDA attempt for an ordinary stream.
- Pass only documented zero values for the reserved `StreamParse` flags and query JP2 color metadata after parsing.

### Improvements

#### YA8 and YA16LE CUDA Zero-Copy

- Add zero-copy output for JPEG 2000 grayscale-plus-alpha video. The decoder interleaves nvJPEG2000's separate luminance and alpha component planes in a CUDA kernel and writes them into FFmpeg's packed `YA8` or `YA16LE` CUDA frame.
- Use `YA8` for source precision 1–8 and `YA16LE` for precision 9–16. If CUDA frame setup or the packing kernel is unavailable, the existing system-memory fallback remains available.
- Extend T48 to compare CPU and CUDA frame hashes at odd dimensions across all YA precisions, verify zero decoder transfers, and play the generated streams through mpv's CUDA-to-D3D11 path.

#### GPU Frame Threading

- Enable FFmpeg frame threading for the nvJPEG2000 decoder. Each frame thread owns an nvJPEG2000 state and CUDA stream, allowing independent frames to execute concurrently on the GPU while preserving CUDA zero-copy output.
- A post-package T54 rerun measured median rates of 14.617 / 24.942 / 27.771 / 26.463 / 26.081 FPS at 1 / 2 / 4 / 6 / 8 GPU decoder threads on the 4K GBRP8 sample. Four threads were fastest among the tested settings; 6 and 8 threads were slightly slower.
- All thread settings matched the system-memory reference frame hashes and showed no decoder DtoH or CPU packing.

#### Portable JPEG 2000 Autotuner

- Add the first-party Lua autotuner at `scripts/jpeg2000_autotune.lua`, alongside the other top-level portable folders.
- Let mpv auto-load it from the executable-directory `scripts/` folder while reading `mpv/mpv.conf`; this keeps the archive relocatable without a second explicit `script=` entry that would run the tuner twice.
- On local JPEG 2000 files, probe the bundled `ffmpeg.exe` and `ffprobe.exe` for 120 frames at the configured candidate counts, then apply the fastest result through `hwdec-threads`.
- Cache the selected count in `mpv/jpeg2000-thread-cache.json`; non-JPEG 2000 files exit without changing the decoder setting, and subsequent opens of the same stream can start playback without another probe.
- Classify the stream before applying any fallback, so helper failures and non-JPEG 2000 files preserve the user's existing `hwdec-threads` value.
- Use the actual FFmpeg frame count and `-benchmark` `rtime`, two samples per candidate, a median result, and a 3% selection margin to avoid choosing extra GPU instances for measurement noise.
- Use a seven-day default positive cache TTL with cache format version 5, while retaining a separate negative cache lifetime for failed probes.
- Leave `hwdec-threads` unchanged when NVIDIA or the FFmpeg helper is unavailable for a confirmed JPEG 2000 stream; the tuner does not apply a misleading fallback override.
- Treat partial probe results as temporary: apply the best measured count for the current playback session, but never store an incomplete candidate set as a positive cache entry.
- Skip the remaining repeats for a candidate after its first failed measurement, so a known-bad candidate cannot consume the entire probe budget.
- Distinguish an aborted subprocess timeout (`timeout; subprocess aborted`) from a process that never started (`subprocess did not start`) in diagnostics.
- Add bounded positive and negative cache lifetimes, file and toolchain identity tokens, cache backup recovery, detailed subprocess failure reporting, and the stable `nvjpeg2k-autotune-gpu-ready` GPU evidence marker.
- Show a centered OSD report during JPEG 2000 tuning with percentage progress, per-candidate FPS, selected thread count, zero-copy transfer-counter status, and sampled NVIDIA GPU load, power, temperature, and VRAM. In-flight progress is an estimate; completed measurements are exact. New positive cache entries retain the zero-copy result; older entries are displayed as not re-checked.
- Resolve FFmpeg helpers beside the portable script before consulting PATH, avoid the media working directory, and use the absolute System32 `where.exe` with a PATH-only selector. The tuner therefore uses the matching bundled `ffmpeg.exe`, `ffprobe.exe`, and decoder DLL set when launched from any working directory.
- Use a separate eight-second metadata timeout for `ffprobe`; decoder measurements retain the bounded probe timeout.

#### Performance (NVIDIA GeForce RTX 4070 SUPER)

| GPU workload | Before | After | Change |
|---|---:|---:|---:|
| 4K GBRP8 decoder throughput, median | 14.617 FPS at 1 thread | 27.771 FPS at 4 threads | 1.900× (+90.0%) |
| mpv D3D11 output drops over 10 seconds | 92 at 1 thread | 0 at 4 threads | 92 fewer |
| Dedicated VRAM during the D3D11 run | 443.59 MiB at 1 thread | 527.59 MiB at 4 threads | +84.00 MiB (+18.9%) |

- The D3D11 comparison held `vd-lavc-threads=1` constant and varied only `hwdec-threads`.
- Nsight Systems observed one CUDA stream at one thread and four streams at four threads in the shared FFmpeg CUDA context. Up to four tier-1 kernels overlapped; their combined interval fell from 3.940 seconds to 2.418 seconds.

#### Video throughput comparison

The following table records the measured video workloads used to choose the GPU frame-thread configuration. T54 isolates the thread-count change in the current decoder. T55 compares a saved pre-frame-threading decoder with the v2.5.0 decoder on the same 12-bit video.

| Test | Sample | Format | Baseline | Best v2.5.0 result | Change | Validation |
|---|---|---|---:|---:|---:|---|
| T54 | `test_4k_30s.mkv` | 4K `GBRP8` | 14.617 FPS at 1 thread | 27.771 FPS at 4 threads | 1.900× / +90.0% | CUDA zero-copy, frame-hash parity, and 0 mpv output drops in the 4-thread D3D11 run |
| T55 (temporary) | `test_12bit_1min_144mbps.mkv` | 1998×1080 `GBRP12LE`, 12-bit, 24 FPS | 37.379 FPS at 1 thread using the saved pre-frame-threading DLL | 104.234 FPS at 8 threads on the full-file v2.5.0 median; 107.775 FPS peak in the 7–11 thread sweep | 2.789× / +178.9% | CUDA zero-copy, no decoder DtoH/CPU packing, and byte-identical frame hashes |

- T54's baseline is the current decoder at one thread, so it measures the effect of concurrent frame decoding rather than a historical release-to-release change.
- T55 uses the saved `avcodec-63.dll` from the pre-GPU-frame-threading package as its controlled before artifact. It is not a rebuild of every library from v2.4.0.

### Regression Coverage

- T49 verifies NLT type 1 and 2 fallback followed by CUDA resumption on an ordinary packet.
- T51 verifies asynchronous decode cleanup after a DtoH enqueue error and software fallback after failed synchronization.
- T52 verifies retry after a transient CUDA context-entry failure during close.
- T53 verifies that persistent synchronization failure prevents unsafe CUDA-state destruction and DLL unloading.
- T48 validates 107 generated pixel-format and precision combinations against the software decoder; the YA subset also passes odd-dimension mpv D3D11 playback with matching frame hashes and no decoder transfers.
- T54 measures zero-copy throughput at 1, 2, 4, 6 and 8 GPU decoder threads, checks FFmpeg decoder instance counts and transfer counters, compares frame hashes with system-memory decoding, and profiles GPU stream overlap with Nsight Systems.
- T55 is a temporary standalone 12-bit throughput benchmark. Its script is kept under `tmp/nvjpeg2k_12bit_throughput_20261211/`, is not registered in `agent/run_all_tests.ps1`, and its measured artifacts remain under `tests/results/nvjpeg2k_12bit_throughput_20261211/`.
- The 2026-12-12 autotuner recheck passed with `tests/results/jpeg2000_autotune_recheck_20261212/run_recheck.ps1` and the focused candidate-failure test: bundled-helper selection, no-NVIDIA setting preservation, partial-budget non-caching, failed-candidate repeat skipping, complete GPU marker detection, and seven-day TTL behavior.
- The GPU frame-scaling check passed with `tests/results/jpeg2000_autotune_recheck_20261212/measure_frame_scaling.ps1`; 2 versus 4 GPU threads kept the same ranking at 32 and 240 frames, so the 120-frame default was retained.
- T51-T53 use the production FFmpeg decoder and a real NVIDIA decode, then inject the specific CUDA API failure through the decoder's function pointer. The injected failure establishes the decoder's response; it does not claim that the driver failed spontaneously.

### Verification

- Focused release-candidate regression selection: 17 passed, 0 failed, 0 skipped. The expanded T48 matrix covers 107 format and precision combinations; all 107 passed.
- JPEG 2000 sample corpus: 29 passed, 0 failed; four NLT samples emitted expected fallback warnings.
- Runtime DLL audit: 55 PE files scanned; all non-system imports resolved.
- Portable autotuner audit: CUDA probing, cache hit, failure cache, cache expiry, backup recovery, non-JPEG 2000 preservation, same-path file invalidation, bundled helper resolution, and dynamic DLL-token coverage passed on an RTX 4070 SUPER.
- Post-package T54 rerun passed on the final ZIP's decoder DLL: median 14.617 / 24.942 / 27.771 / 26.463 / 26.081 FPS at 1 / 2 / 4 / 6 / 8 GPU decoder threads; frame hashes matched and zero-copy stayed enabled for every setting.
- The generated FFmpeg patch applies cleanly to the FFmpeg 9.0.2 base tag.
- Updated Windows ZIP passed archive integrity and independent content checks: 69 files, 6 folders, 80,225,589 compressed bytes. Archive SHA-256: `35317A07DE5949A52660BC2D563537B36974CBD7CEAE659372557488C1C05DC1`.
- The archive contains `avcodec-63.dll` with SHA-256 `36BAC297C5B8538A22AE1A7B6309932FDF8D289DD51213FE520C6B0470727EBD` and `mpv.exe` with SHA-256 `0E799DCC512C0A86977E46B9BDF415D3B8A0A4451623EE1846058408F6995D81`.
- The archive contains `scripts/jpeg2000_autotune.lua` with SHA-256 `E4F14E9E5F81D3D01DB69ECF76B05BB47EAFD6FA394D6135E0D9CADA82967E63`.
- The bundled `ffmpeg.exe` decoded 120 CUDA frames from the extracted archive with four decoder instances and zero decoder transfer counters, with `PATH` limited to the packaged folder and Windows system directory.
- The final ZIP was extracted and every file matched its archive member digest. A 10-second 4K D3D11 playback smoke from that extracted payload passed with four GPU decoder readiness markers, 11 GPU frame-stat samples with zero output and decoder drops, and no decoder transfer-counter lines. Evidence: `tests/results/nvjpeg2k_release_package_smoke_20261213/mpv-final-archive-smoke.log`.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — Adds the v2.5.0 JPEG 2000 decoder recovery fixes, FFmpeg frame threading for GPU throughput, and CUDA zero-copy output for `YA8` / `YA16LE`.

### Component Versions

- **mpv**: v0.42.0-dev-gd62a98e24-dirty
- **FFmpeg**: n9.0.2-6-g0d0654b1
- **nvJPEG2000**: 0.12.0
- **libplacebo**: v7.387.0
- **NVIDIA GPU / driver**: GeForce RTX 4070 SUPER / 621.47
