## v2.9.0 — JPEG 2000 Runtime Improvements

### Improvements & Bug Fixes

#### nvJPEG2000 Decoder and CUDA Interop
- Improve cleanup and error handling for asynchronous CUDA decode work.
- Extend CUDA frame transfer support for planar GBR and additional JPEG 2000 pixel formats, including odd frame dimensions.
- Preserve decoder resources when CUDA synchronization fails during shutdown, avoiding unsafe release of state still used by GPU work.

### Performance Comparison (v2.8.0 → v2.9.0)

Benchmark stream: `[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` (`1998×1080`, 12-bit XYZ). Results were measured on an NVIDIA GeForce RTX 4070 SUPER with driver `621.47`. Decoder throughput is the median of three 240-frame runs for each output and thread configuration. Ranges show the minimum and maximum run.

| Output | Threads | v2.8.0 FPS (range) | v2.9.0 FPS (range) | Change | Speedup |
|---|---:|---:|---:|---:|---:|
| System memory | 1 | 163.265 (160.750-163.488) | 162.712 (162.053-163.154) | -0.34% | 0.997x |
| System memory | 2 | 156.148 (156.047-156.352) | 190.024 (188.383-190.476) | +21.69% | 1.217x |
| System memory | 4 | 148.976 (148.976-150.470) | 188.828 (185.471-188.828) | +26.75% | 1.268x |
| System memory | 8 | 141.011 (140.680-141.928) | 183.767 (183.767-185.042) | +30.32% | 1.303x |
| System memory | Auto | 132.523 (130.506-133.111) | 194.805 (183.767-195.122) | +47.00% | 1.470x |
| CUDA | 1 | 208.514 (204.778-208.877) | 206.009 (205.656-209.241) | -1.20% | 0.988x |
| CUDA | 2 | 340.426 (335.196-343.348) | 337.553 (336.606-343.348) | -0.84% | 0.992x |
| CUDA | 4 | 488.798 (481.928-488.798) | 493.827 (480.962-502.092) | +1.03% | 1.010x |
| CUDA | 8 | 504.202 (486.815-509.554) | 482.897 (481.928-520.607) | -4.23% | 0.958x |
| CUDA | Auto | 445.269 (440.367-471.513) | 471.513 (467.836-474.308) | +5.89% | 1.059x |

The measurement confirms a substantial gain for system-memory decoding with two or more explicit threads and with automatic thread selection. CUDA output remains close to the baseline; it improves slightly at four threads and in automatic mode. The 8-thread CUDA result varied across runs.

#### mpv CUDA/D3D11 Playback

The median playback throughput for the first 10 seconds, without real-time pacing and with four decoder threads, was:

| Version | Median speed (range) | Change |
|---|---:|---:|
| v2.8.0 | 5.343x (5.274-5.390x) | - |
| v2.9.0 | 5.437x (5.210-5.454x) | +1.76% |

### Verification
- Full release regression suite: 48 passed, 0 failed, 0 skipped.
- T58 performance comparison: passed separately with all baseline and candidate runtime DLLs staged beside their executables; both versions passed system-memory, CUDA, and mpv CUDA/D3D11 smoke checks.
- T58 runs only when explicitly selected by the user.

### Patches Updated
- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — Includes the nvJPEG2000 decoder and CUDA interop fixes for this release.

### Component Versions
- **mpv**: v0.42.0-dev-gd62a98e24-dirty
- **FFmpeg**: n9.0.2-6-g0d0654b1
- **nvJPEG2000**: 0.12.0
- **libplacebo**: v7.387.0
