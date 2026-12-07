## v2.2.0 — JPEG 2000 Color Metadata and Decoder Reliability

### Bug Fixes

#### JPEG 2000 decoder

- Preserve complete embedded JP2 ICC profiles as `AV_FRAME_DATA_ICC_PROFILE`, including frames produced through the native software fallback.
- Attach Digital Cinema XYZ colorimetry to individual output frames, preventing SMPTE 428 metadata from leaking into subsequent RGB frames.
- Restore the FFmpeg CUDA frame-pool reference after flush and format renegotiation. Publish replacement pools only after the required references have been allocated successfully.

#### Test infrastructure

- Preserve the actual exit status of staged tests before cleanup and propagate failures from integration scripts and the sample runner.
- Strengthen fixture, frame-count, selected-decoder, pixel comparison, and CUDA allocation assertions. Report hardware-dependent skips separately.

### Improvements

#### JPEG 2000 verification

- Added T34–T46 coverage for hardware frame-pool reuse, all nine zero-copy formats, GPU/software transitions, format changes, repeated seeks, concurrent decoder processes, sample precision, alpha, ICC profiles, and memory/throughput measurements.
- Verified exact sample packing for 8–16-bit grayscale and odd-sized RGBA/YA8 images. Verified byte parity between CUDA and system-memory output across all nine supported zero-copy formats.
- The Windows VRAM soak uses process-specific WDDM dedicated memory counters. A 120-second verification run decoded 2,880 frames with a steady-state VRAM range of 0 MiB at 173.195 MiB.

### Verification

- Standard regression runner: `39 PASSED, 0 FAILED, 0 SKIPPED`.
- JPEG 2000 sample verification: `29 PASSED, 0 FAILED` (four with expected NLT warnings).
- T45: byte-exact ICC preservation and next-frame isolation passed.
- Runtime DLL audit: 55 PE files inspected, all non-system imports resolved.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — JP2 ICC profile preservation, frame-local DCP metadata and CUDA frame-pool reference fixes.

### Component Versions

- **mpv**: `v0.42.0-dev`
- **FFmpeg**: `n9.0.2` with the project decoder patch
- **nvJPEG2000**: `0.12.0.58`
- **VVdeC**: `3.4.0-dev`
- **libdav2d**: bundled AV2 decoder integration
- **libplacebo**: `7.387.0`
- **libass**: `0.17.4`
- **yt-dlp**: `2026.12.06`
