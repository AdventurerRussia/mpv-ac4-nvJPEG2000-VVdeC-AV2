## v3.2.6 — restored JPEG 2000 throughput for threaded system-memory output

### Bug Fixes

#### JPEG 2000 CUDA decoder

- Fixed a synchronization ordering bug in the nvJPEG2000 decoder. On DCP XYZ12 video, decoding with two or more frame threads could become limited to about 200 frames per second even when the GPU and the decoder had more capacity.
- System-memory output now waits for decode completion, CUDA packing and the device-to-host copy in the correct order. Each frame keeps its completion state until the final copy has finished, so concurrent workers no longer interfere with one another.
- The normal threaded system-memory path now keeps the throughput measured in the 3.1.5 release while preserving the CUDA output path and cleanup fixes from 3.2.5.

### Verification

- Regression tests T24, T57, T70, T75 and T76: 5 passed, 0 failed.
- T77 threaded system-memory synchronization guard: source contract and a 24-frame, four-thread DtoH runtime check passed. This test is part of the default test runner.
- NVIDIA Compute Sanitizer `memcheck --leak-check full`: 0 errors and 0 bytes leaked on the DCP sample (CUDA, 4 threads, 10 frames).
- NVIDIA Compute Sanitizer `racecheck`: 0 errors.
- NVIDIA Compute Sanitizer `synccheck`: 0 errors.
- Production decoder smoke test: 240 of 240 frames decoded successfully.

### T58 release performance comparison

Input: `Tenshi no Tamago` DCP, 1998x1080 JPEG 2000 XYZ12, PCM audio. The comparison uses the 3.1.5 release and the fixed 3.2.6 decoder build.

#### FFmpeg system-memory decode

| Frame threads | 3.1.5 FPS | 3.2.6 FPS | Change |
|---:|---:|---:|---:|
| 1 | 182.788 | 180.180 | -1.43% |
| 2 | 307.298 | 298.879 | -2.74% |
| 4 | 461.538 | 465.116 | +0.78% |
| 8 | 513.919 | 490.798 | -4.50% |
| Auto | 516.129 | 518.359 | +0.43% |

#### FFmpeg CUDA decode

| Frame threads | 3.1.5 FPS | 3.2.6 FPS | Change |
|---:|---:|---:|---:|
| 1 | 202.703 | 197.044 | -2.79% |
| 2 | 340.909 | 329.218 | -3.43% |
| 4 | 508.475 | 492.813 | -3.08% |
| 8 | 564.706 | 542.986 | -3.85% |
| Auto | 538.117 | 541.761 | +0.68% |

#### mpv CUDA/D3D11 playback

|  | 3.1.5 | 3.2.6 | Change |
|---|---:|---:|---:|
| Playback speed | 5.195x | 5.339x | +2.77% |

The earlier ~200 FPS ceiling is absent in the fixed build: threaded system-memory decoding scales to 465 FPS at four threads and 518 FPS with automatic threading on this sample.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — updated with the corrected frame-thread synchronization path.
- `src/nvjpeg2kdec.c` — synchronized with the reviewed FFmpeg decoder source.

### Component Versions

- **mpv**: v0.42.0-dev-g1df7813ca.
- **FFmpeg**: n9.0.2-17-g600c2fa4 / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`87e001a`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.

### Build Artifact

The final portable archive is `MPV-AC4-nvJPEG2000-Windows-3.2.6-x64.zip`.

- Archive SHA-256: `51C60A3156D1449061ABA2C21DB6B8C0B5948F3C233C1C530C4A3D1069268B7B`.
- Archive size: `80,673,593` bytes.
- Portable `mpv.exe` SHA-256: `017D497BB4D66E25065C2E3766884A9C8117EFDAECFEBFE779B8FB91D8041CEF`.
