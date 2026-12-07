## v2.1.0 — CUDA–D3D11 Interop Hardening and Release Tooling

### Bug Fixes

#### JPEG 2000 NLT marker parsing

- Fixed NLT marker pre-scanning in `nvjpeg2kdec` to parse the 16-bit `Cnlt` field and inspect every `Cnlt/Tnlt/BDnlt` record.
- Prevented a component-index byte from being mistaken for NLT Type 3, avoiding incorrect software-fallback selection for affected JPEG 2000 streams.

#### CUDA–D3D11 interop error handling

- Fixed the CUDA–D3D11 transfer error path so a failed external wait cannot report success and leave a D3D11 resource mapped.
- Added explicit mapped-plane tracking and error-path signaling before returning from a failed CUDA copy.
- Treats `cuStreamSynchronize()` failures as transfer failures instead of silently completing the frame.
- Removed unreachable initialization cleanup and made CUDA graphics-resource registration cleanup deterministic.

### Improvements

#### Interop verification

- Added T31 source-level contracts for COM ownership, CUDA mapped-state cleanup, shared-resource usage, and initialization cleanup.
- Added T32 staged lifecycle and format-sequence coverage for `GBRP12LE`, `YUV420P10LE`, `YUV422P`, and software fallback transitions.
- Added T33 D3D11 CUDA-versus-software pixel parity coverage for `GBRP12LE` with a one-LSB tolerance.
- Kept full CUDA stream synchronization unchanged because the audited path showed no correctness failure; performance changes require a separate measured A/B benchmark.

#### Release and test infrastructure

- Added a mandatory project preflight that checks the mounted `R:` environment, fixture files, runtime DLL inventory, release prerequisites, and release notes.
- Added unified build/test, runtime DLL audit, release preparation, mirror synchronization, and GitHub release entry points.
- Made DLL-dependent tests launch from a staged directory containing the complete FFmpeg runtime, preventing false failures caused by Windows DLL search paths.
- Added prebuilt five-second JPEG 2000, VVC, and AV2 playback fixtures to the general player test matrix; tests only play the fixtures and never encode during the test run.
- Refreshed release packaging validation for runtime imports, clean portable contents, standard ZIP/Deflate archives, and the automatic NVIDIA/AMD D3D11 profile.

### Verification

- Full regression runner: `29 PASSED, 0 FAILED`.
- CUDA–D3D11 lifecycle stress test: `7 PASSED, 0 FAILED`.
- D3D11 CUDA-versus-software pixel parity: maximum absolute delta `1` LSB; mean absolute delta `0.01043` for the tested `GBRP12LE` fixture.
- JPEG 2000 sample verification: `29 PASSED, 0 FAILED`.
- Runtime DLL audit: `55` PE files inspected, `0` unresolved imports.
- mpv patch-chain validation: passed.
- `git diff --check`: passed.
- The release verification does not claim a long-soak leak proof, multi-GPU coverage, or an interop performance improvement; those remain environment- or benchmark-specific follow-up work.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — synchronized CUDA zero-copy decoder and packing sources.
- `patches/mpv-0.42.0-cuda-d3d11-interop.patch` — synchronized CUDA–D3D11 error-path and cleanup fixes.

### Component Versions

- **mpv**: `v0.42.0-dev`
- **FFmpeg**: `n9.0.2` with the project decoder patch
- **nvJPEG2000**: `0.12.0.58`
- **VVdeC**: `3.4.0-dev`
- **libdav2d**: bundled AV2 decoder integration
- **libplacebo**: `7.387.0`
- **libass**: `0.17.4`
- **yt-dlp**: updated during release packaging
