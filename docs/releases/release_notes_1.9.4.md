## v1.9.4 — JPEG 2000 Audit Fixes and Zero-Copy Color Correctness

### Bug Fixes

#### CUDA zero-copy JPEG 2000 output

- Fixed RGB component-to-plane mapping in the CUDA zero-copy path for `GBRP12LE`.
- CUDA output now follows the same `plane_map={2,0,1}` contract as the system-memory path, preventing R/G/B plane rotation.
- Added a per-plane comparison between CUDA output and the decoder's system-memory reference path.

#### Gray + alpha streams

- Disabled unsupported GPU packing for packed `YA8` and `YA16LE` formats.
- Two-component gray + alpha streams now use the existing software JPEG 2000 fallback instead of entering the planar CUDA packing path.

#### Sticky fallback signatures

- Stream signatures now include chroma subsampling for all supported components, preventing stale sticky fallback decisions when component 1 or 2 subsampling changes.

### Improvements

#### Build and patch synchronization

- Fixed the patch synchronization helper so generated `ffmpeg-9.0.2-nvjpeg2k.patch` files are persisted to both the local tree and repository mirror.
- Improved the MSYS2 runner's handling of GCC child-process runtime DLLs on Windows.

### Verification

- Full decoder regression suite: `11 passed, 0 failed`.
- Sample verification: `29 passed` (`25` GPU paths and `4` software fallbacks), `0 failed`.
- CUDA zero-copy T14 validation: CUDA context supplied by FFmpeg, CUDA hardware frames, `GBRP12LE` output, and per-plane mapping comparison passed.
- No performance claims are made by this release without new benchmark measurements.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — zero-copy plane mapping, YA fallback, and complete component subsampling signatures.

### Component Versions

- **mpv**: `v0.42.0-dev`
- **FFmpeg**: `n9.0.2`
- **nvJPEG2000**: `0.12.0.58`
- **VVdeC**: `3.4.0-dev`
- **libdav2d**: bundled AV2 decoder integration
