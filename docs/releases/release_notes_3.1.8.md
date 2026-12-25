## v3.1.8 — Updated AV2 dav2d Decoder

### Improvements

#### `libdav2d` AV2 Decoder

- Updated the bundled `dav2d` source from the current `dav2d-main` archive.
- Rebuilt the release FFmpeg integration and relinked `avcodec-63.dll` against the refreshed static `libdav2d.a`.
- Preserved AV2 decoding through FFmpeg's `libdav2d` decoder for IVF (`AV02`), Matroska (`V_AV2`), and MP4 (`av02`) inputs.
- Removed stale object members from the static archive before relinking, preventing incompatible `Dav2dContext` layouts from being mixed during the build.

#### Release Tooling

- The GitHub release uploader now rejects an existing tag that points to a different source commit before release-note metadata can hide the source mismatch.

#### Performance (AMD Ryzen 5 9600X)

The table reports the median throughput of three runs after one warm-up run. Each run decodes 600 AV2 frames through FFmpeg with `-c:v libdav2d`; the GPU is not used by this software-decoding benchmark.

| Input | Resolution | Before | After | Change |
|---|---:|---:|---:|---:|
| `test_av2_10s.ivf` | 640×360 | 4,477.6 FPS (6 threads) | 5,882.4 FPS (12 threads / auto) | +31.4% |
| `test_av2_10s.mkv` | 640×360 | 4,379.6 FPS (auto) | 5,882.4 FPS (auto) | +34.3% |
| `test_av2_10s.mp4` | 640×360 | 4,545.5 FPS (6 threads) | 5,825.2 FPS (6 threads) | +28.2% |
| `av2_5s.mkv` | 640×360 | 4,477.6 FPS (6 threads) | 5,825.2 FPS (8 threads / auto) | +30.1% |
| `avm_bus_352x288.ivf` | 352×288 | 2,777.8 FPS (6 / 12 threads) | 3,921.6 FPS (6 threads) | +41.2% |

### Verification

- `ffmpeg -c:v libdav2d -i samples/av2/test_av2_10s.ivf -frames:v 5 -f null NUL` completed with exit code `0` after the rebuild.
- FFmpeg reports `libdav2d` as the AV2 decoder (`codec av2`).
- The AV2 benchmark covered five inputs and 35 thread configurations; every post-update run completed successfully.
- The full release regression suite passed **60/60** suites with 0 failures and 0 skips.
- JPEG 2000 sample verification passed **29/29** samples; four expected NLT warnings were reported separately.
- Runtime import auditing passed for the staged portable player and all bundled DLLs.

### Patches Updated

- `patches/ffmpeg-9.0.2-libdav2d.patch` — retained the FFmpeg `libdav2d` integration while updating the linked dav2d implementation used by the release build.

### Component Versions

- **mpv**: v0.42.0-dev-g1775a4be2.
- **FFmpeg**: n9.0.2-14-g55ed69e5 / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`00607ca`).
- **libdav2d**: 0.0.1 (API 1.0.0; refreshed from the current dav2d archive).
- **yt-dlp**: 2026.12.12.
