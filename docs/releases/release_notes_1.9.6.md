## v1.9.6 — SIMD JPEG 2000 CPU Packing

### Improvements

#### SIMD sample packing (`nvjpeg2k_pack.h`)

- Added runtime CPU dispatch for the JPEG 2000 system-memory packing path: `AVX2` → `SSE2` → scalar fallback.
- Vectorized the common 8-bit and 16-bit mask/shift conversion loops used by `pack_plane()`.
- Vectorized `XYZ12LE` component interleave and 12-bit-to-16-bit container alignment.
- Preserved the scalar fallback for unsupported CPUs and non-x86 builds.
- Kept byte-for-byte output parity with the independent scalar reference implementation.

#### Regression coverage

- Added `tests/test_t23_simd_pack.c` to validate scalar, SSE2, and AVX2 dispatch paths against an independent scalar reference.
- Added `tests/benchmark_t23_simd_pack.c` and `agent/benchmark_nvjpeg2k_pack.ps1` for repeatable scalar-control versus SIMD measurements.
- Registered T23 in `agent/run_all_tests.ps1` so the SIMD packing test runs with the complete regression suite.

### Bug Fixes

#### DCP XYZ12LE colorimetry on software fallback

- Propagated SMPTE ST 428-1 metadata (`smpte428` primaries and transfer, `gbr`/XYZ colorspace, and full range) to `XYZ12LE` frames when a DCP stream enters the software fallback path.
- Applied the DCP metadata before early fallback exits and synchronized it when the fallback decoder is reused for a new stream signature.
- Added `tests/test_t24_xyz12_colorimetry.c` for normal system-memory decode and forced software fallback coverage.

#### Performance (focused helper benchmark)

Seven-run medians on a padded `1920×1080` workload, comparing the scalar control build with the AVX2-dispatched build:

| Workload | Scalar median | AVX2 median | Throughput change |
|---|---:|---:|---:|
| `pack_plane()` — 3 × `9 → 10` planes | `49.074 ms` | `40.098 ms` | `+22.4%` |
| `XYZ12LE` interleave and alignment | `160.329 ms` | `130.410 ms` | `+22.9%` |

The end-to-end decoder run remained within measurement noise because GPU decode, CUDA synchronization, and process overhead dominate the short test. No end-to-end FPS improvement is claimed for this change.

### Verification

- Full regression: `21 PASS, 0 FAILED`.
- Sample suite: `29 PASS` (`25` GPU, `4` software-fallback checks).
- Scalar and AVX2 benchmark checksums matched.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — added `nvjpeg2k_pack.h`, integrated SIMD CPU packing, and fixed DCP `XYZ12LE` metadata propagation in the JPEG 2000 decoder.

### Component Versions

- **mpv**: `v0.42.0-dev`
- **FFmpeg**: `n9.0.2`
- **nvJPEG2000**: `0.12.0.58`
- **VVdeC**: `3.4.0-dev`
- **libdav2d**: bundled AV2 decoder integration
