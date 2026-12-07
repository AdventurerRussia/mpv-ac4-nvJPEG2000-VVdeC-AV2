## v2.0.0 — JPEG 2000 Decoder Audit Fixes and Runtime Hardening

### Bug Fixes

#### JPEG 2000 parser and fallback state

- Fixed NLT marker pre-scanning to parse the 16-bit `Cnlt` field, inspect every `Cnlt/Tnlt/BDnlt` record, and avoid mistaking a component index containing byte value `3` for NLT Type 3.
- Extended sticky software-fallback signatures to include precision and signedness for every supported component, preventing unrelated component layouts from being treated as the same stream.
- Honored an explicit `AV_PIX_FMT_NONE` result from FFmpeg format negotiation. The decoder now aborts before allocating or decoding a frame when the caller rejects all offered formats.
- Fixed the shared `hw_pool_size` option layout in the non-Windows decoder branch so the source compiles consistently when the decoder is enabled there.

### Improvements

#### Regression coverage

- Added T28 GPU-free regression coverage for 16-bit NLT fields, multi-component records, truncated markers, per-component sticky signatures, and explicit format-negotiation rejection.
- Added T29 source-layout coverage for the non-Windows option table.
- Registered T29 in `agent/run_all_tests.ps1` and documented T28/T29 in `GEMINI.md`.

#### Release packaging

- Rebuilt and deployed the corrected `avcodec-63.dll` to the install prefix and portable player runtime.
- Refreshed the standalone FFmpeg patch and repository mirror from the authoritative decoder source.

### Verification

- Full regression runner: `26 PASSED, 0 FAILED`.
- T14 CUDA zero-copy: byte-exact GBRP12LE parity, 24-frame zero-DtoH run, framehash parity, and CUDA fallback checks passed.
- T15 differential/resilience suite: `20 PASSED, 0 FAILED`.
- T25 CUDA–D3D11 interop and T26 D3D11VA fallback: passed.
- T28/T29 focused audit regressions: passed.
- Release archive: `MPV-AC4-nvJPEG2000-Windows-2.0.0-x64.zip`, standard ZIP/Deflate, `80,402,021` bytes; `7z t` passed.
- Portable archive validation: 56 DLLs, no `.lua` files, empty placeholder directories/configs preserved, and automatic NVIDIA/AMD `mpv.conf` profile verified.
- Portable `mpv/mpv.conf` explicitly contains `nvapi-power=auto`.
- No performance claims are made by this release without new benchmark measurements.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — synchronized with the corrected JPEG 2000 decoder, loader, and packing sources.

### Component Versions

- **mpv**: `v0.42.0-dev` (source commit `d62a98e24a76dea77d284def8c4a1029bfe2c8e7`)
- **FFmpeg**: `n9.0.2` with the project decoder patch
- **nvJPEG2000**: `0.12.0.58`
- **VVdeC**: `3.4.0-dev`
- **libdav2d**: bundled AV2 decoder integration
- **libplacebo**: `7.387.0`
- **libass**: `0.17.4`
- **yt-dlp**: `2026.12.06`
