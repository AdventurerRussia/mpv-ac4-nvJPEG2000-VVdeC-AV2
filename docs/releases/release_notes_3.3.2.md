## v3.3.2 — AV1 decoder selection and performance matrix

### AV1 decoding

- FFmpeg now includes VideoLAN dav1d 1.6.0 as a static software decoder. mpv prefers `libdav1d` for AV1 when no compatible hardware decoder is available or hardware decoding is disabled. No separate dav1d DLL is required.
- FFmpeg's native `av1` decoder in this build is hardware-only. When requested on supported hardware, mpv can select that native path; the benchmark below recorded DXVA2 on the tested NVIDIA GPU.
- The T90 benchmark now records the selected hardware backend and verifies the exact decoded frame count before calculating FPS. It compares the native hardware path with software-only `libdav1d`.

### AV1 decode throughput

The synthetic AV1 inputs use `testsrc2` with temporal noise and were encoded with NVIDIA `av1_nvenc` (`p7`, high-quality tuning, CBR). Each input contains exactly 240 frames at 24 fps. Target bitrates range from 5 Mbps at 360p to 160 Mbps at 8K; actual average bitrate is included in the table.

The test system had an AMD Ryzen 5 9600X (6 cores / 12 threads), NVIDIA GeForce RTX 4070 SUPER, Windows 11 Pro build 26300 and NVIDIA driver 621.47. The native FFmpeg `av1` decoder used DXVA2; Dav1d ran with FFmpeg hardware acceleration disabled. Each decoder path ran three times at 1, 2, 4, 8 and automatic thread counts. “Max” is the fastest of the 15 runs; the value in parentheses is the median from the thread mode with the highest median. FPS is decoded frames divided by FFmpeg `-benchmark` real time.

| Resolution | Target / actual bitrate (Mbps) | Native `av1` DXVA2 GPU max (median) FPS | `libdav1d` software max (median) FPS | DXVA2 / Dav1d peak |
|---|---:|---:|---:|---:|
| 360p | 5 / 5.1 | 1,589.4 (1,558.4) | 851.1 (851.1) | 1.87x |
| 480p | 8 / 8.3 | 1,081.1 (1,066.7) | 524.0 (521.7) | 2.06x |
| 720p | 16 / 16.6 | 631.6 (623.4) | 248.4 (246.9) | 2.54x |
| 1080p | 32 / 33.2 | 328.8 (327.9) | 117.5 (117.2) | 2.80x |
| 1440p | 48 / 49.9 | 222.6 (222.0) | 76.7 (76.6) | 2.90x |
| 4K (3840×2160) | 80 / 83.2 | 123.3 (123.1) | 43.1 (43.0) | 2.86x |
| 8K (7680×4320) | 160 / 166.5 | 47.3 (47.2) | 56.5 (56.2) | 0.84x |

The 8K result shows software Dav1d reaching a higher peak on this CPU than the DXVA2 path on this test system. The table describes decode-to-null throughput for these generated clips; playback performance can vary with stream content, output and driver.

### Verification

- T90: all seven resolution fixtures passed; all 210 decoder runs decoded exactly 240 frames with no decode errors.
- Release regression suite: 75 passed, 0 failed, 0 skipped. JPEG 2000 sample verification: 29 passed, 0 failed. Runtime DLL audit: 55 PE files scanned, all non-system imports resolved.
- Release archive: `MPV-AC4-nvJPEG2000-Windows-3.3.2-x64.zip`, 81,509,742 bytes (77.73 MiB); SHA-256 `59d9758f71b24cc66afe4ed8bf9742af7df1e36008cb4323e5dd615e78a4230f`.

### Component Versions

- **mpv**: v0.42.0-dev-g59f9d2a11.
- **FFmpeg**: n9.0.2-22-g5458762c / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`87e001a`).
- **dav1d**: 1.6.0, statically linked; source archive SHA-256 `E3793E721F13318E5793F6C6D38DD4584A53870B24A39AF76F1AD2CB2C6D294A`.
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.
