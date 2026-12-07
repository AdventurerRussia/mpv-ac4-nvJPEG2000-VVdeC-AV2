## v2.3.0 — Expanded JPEG 2000 CUDA Output

### New Features and Improvements

- Expanded verified GPU-resident output from nine to 35 planar pixel formats, including GBRP/GBRAP, grayscale, and YUV/YUVA 4:2:0, 4:2:2, and 4:4:4 at supported 8-, 10-, 12-, and 16-bit container depths.
- Added an in-place CUDA sample-alignment kernel for intermediate source precisions. Exact-precision samples continue to decode directly into hardware frames.
- Added 8-bit GBRP zero-copy support for 4K RGB JPEG 2000 and verified CUDA–D3D11 playback.
- Preserved the existing fallback paths for packed YA/XYZ and streams rejected by the NVIDIA runtime. Tested YUV 4:4:0 streams remain unsupported by nvJPEG2000 0.12.

### Bug Fixes

- Corrected CUDA frame transfers to include the final chroma row for odd-height images and propagate CUDA copy failures.

### Verification

- T47 verified byte-exact CUDA/system-memory output for six 4K GBRP frames without decoder host transfers.
- T48 verified 90 format/precision combinations and six representative odd-sized CUDA–D3D11 playback cases.
- On RTX 4070 SUPER, 4K GBRP decoding measured approximately 16.8 FPS before and after zero-copy. GPU-resident output eliminates decoder host transfers without a measured throughput improvement for this particular stream.

- Release validation passed all 41 standard tests, all 29 sample-media checks (including four expected software fallbacks), and the runtime DLL import audit.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — expanded planar CUDA formats, GPU sample alignment, and CUDA transfer fixes.

### Component Versions

- **mpv**: `v0.42.0-dev`
- **FFmpeg**: `n9.0.2` with the project decoder patch
- **nvJPEG2000**: `0.12.0.58`
- **VVdeC**: `3.4.0-dev`
- **libdav2d**: bundled AV2 decoder integration
- **libplacebo**: `7.387.0`
- **libass**: `0.17.4`
- **yt-dlp**: `2026.12.06`
