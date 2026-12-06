# JPEG 2000 SIMD Packing Benchmark

Date: 2026-12-06

## Scope

This benchmark measures task 8 (`pack_plane()` and `XYZ12LE` packing) with a
scalar control build and the SIMD build. The two builds use the same FFmpeg,
nvJPEG2000, and input sources; only the `avcodec-63.dll` packing mode differs:

- `avcodec-63-scalar.dll`: built with `NVJPEG2K_PACK_FORCE_SCALAR`.
- `avcodec-63-simd.dll`: normal runtime dispatch, selecting AVX2 on this host.

The focused test calls the production helpers directly on a padded 1920×1080
workload. It uses three 16-bit component planes containing 9-bit samples and
packs them to 10-bit planes (`9 → 10`), plus a separate `XYZ12LE` workload.

## Results

Seven 200-iteration runs were measured. Checksums matched between scalar and
AVX2 for each workload.

| Workload | Scalar median | AVX2 median | Time reduction | Throughput change |
|---|---:|---:|---:|---:|
| `pack_plane()` — 3 × `9 → 10` planes | 49.074 ms | 40.098 ms | 18.3% | +22.4% |
| `XYZ12LE` interleave and alignment | 160.329 ms | 130.410 ms | 18.7% | +22.9% |

The end-to-end decoder run remained within measurement noise because GPU
decode and CUDA synchronization dominate the short test. Exact-precision
12-bit streams use the existing copy path and do not exercise the SIMD
conversion loop.

## Conclusion

Task 8 produces a measured ~22% throughput increase in the targeted CPU
packing work with byte-identical output. No end-to-end FPS claim is made
because the complete decoder run is not packing-bound on this host.
