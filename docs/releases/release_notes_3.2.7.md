## v3.2.7 — lower CPU overhead for JPEG 2000 system-memory output

### JPEG 2000 CUDA decoder

- Added a direct pinned-frame output path for exact-precision planar system-memory formats.
- After `nvjpeg2kDecode()`, `cuMemcpyDtoHAsync()` now writes each decoded component directly into the final `AVFrame` plane supplied by the decoder-owned pinned frame pool.
- The planes share one contiguous pinned allocation with per-plane offsets, which reduces pool locking and per-plane `AVBufferRef` work.
- The old CPU staging and `pack_frame()` step is skipped on this path. Decoder transfer counters report `CPU pack calls=0` when the path is active.
- The optimization is selected only when the component layout is planar, each component maps to a distinct output plane, `step` equals the bytes per sample, and `sample_shift == 0`.
- Packed XYZ12/YA formats, shifted precision, unsupported layouts, pinned allocation failures and CUDA transfer failures retain their existing specialized or fallback paths.
- Fixed decoder close error propagation (R12): `DecodeStateDestroy`, JPEG 2000 stream/handle destruction, CUDA event/stream destruction, and decoder-owned CUDA buffer/cache release failures now return `AVERROR_EXTERNAL` through `nvjpeg2k_decode_close()`. Failed cleanup retains the affected CUDA DLL/resource references so an in-flight operation is not released prematurely.

### Verification

- T78 system-memory correctness: 6 requested frames matched the native decoder through the project differential comparator; `CPU pack calls=0`; `pinned planar frames=1`.
- T79 performance comparison: 3.2.6 release archive versus the 3.2.7 candidate, 120 frames per run, five measured runs per mode, one warm-up excluded.
- Targeted decoder regressions T20, T21, T23, T24, T45, T56, T57, T77 and T78: 9 passed, 0 failed, 0 skipped.
- Audit regressions T61 and T82 now inject allocator cleanup failures, verify all requested frames are still produced, and check that the decoder close callback records `AVERROR_EXTERNAL`. T61 passed all 12 fault and recovery scenarios; T82 passed.

### T79 performance: 3.2.6 versus 3.2.7

Input: `R:\samples\jpeg2000\test_12bit_1min_144mbps.mkv` (12-bit GBR planar JPEG 2000, system-memory output). CPU time is `utime + stime` divided by decoded frames; values are medians of five measured runs.

| Frame threads | 3.2.6 FPS | 3.2.7 FPS | FPS change | 3.2.6 CPU s/frame | 3.2.7 CPU s/frame | CPU reduction | 3.2.6 wall s | 3.2.7 wall s |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 38.860 | 40.188 | +3.42% | 0.025517 | 0.025000 | +2.02% | 3.088 | 2.986 |
| 4 | 85.653 | 90.909 | +6.14% | 0.034117 | 0.030992 | +9.16% | 1.401 | 1.320 |
| auto | 89.485 | 93.458 | +4.44% | 0.025517 | 0.023825 | +6.63% | 1.341 | 1.284 |

All three thread modes reduce measured CPU time and wall time: CPU reduction is 2.02% at one thread, 9.16% at four threads and 6.63% with automatic threading, while FPS rises by 3.42%, 6.14% and 4.44%. The decoder removes the full CPU packing pass in all candidate runs. The correctness test confirms that the direct pinned output preserves the native pixel result.

### T58 DCP performance: 3.2.6 versus 3.2.7

Input: `M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv`. The test used an NVIDIA GeForce RTX 4070 SUPER (driver 621.47), three 240-frame decoder runs per configuration, and three 10-second mpv CUDA/D3D11 playback runs.

| Output | Threads | 3.2.6 FPS (range) | 3.2.7 FPS (range) | Change |
|---|---:|---:|---:|---:|
| System memory | 1 | 192.462 (192.154–193.081) | 189.873 (188.828–190.627) | -1.35% |
| System memory | 2 | 312.094 (312.094–312.907) | 314.136 (311.284–314.961) | +0.65% |
| System memory | 4 | 468.750 (453.686–470.588) | 460.653 (456.274–479.042) | -1.73% |
| System memory | 8 | 517.241 (506.329–518.359) | 510.638 (509.554–516.129) | -1.28% |
| System memory | Auto | 512.821 (506.329–515.021) | 526.316 (522.876–534.521) | +2.63% |
| CUDA | 1 | 212.389 (209.790–213.523) | 211.827 (209.790–213.333) | -0.26% |
| CUDA | 2 | 344.828 (326.975–349.854) | 350.877 (348.331–353.461) | +1.75% |
| CUDA | 4 | 524.017 (504.202–536.913) | 509.554 (496.894–512.821) | -2.76% |
| CUDA | 8 | 578.313 (559.441–591.133) | 583.942 (579.710–586.797) | +0.97% |
| CUDA | Auto | 533.333 (496.894–558.140) | 552.995 (541.761–554.273) | +3.69% |

#### mpv CUDA/D3D11 playback

| Version | Median speed (range) | Change |
|---|---:|---:|
| 3.2.6 | 5.427x (5.363–5.472x) | — |
| 3.2.7 | 5.429x (5.405–5.475x) | +0.04% |

T58 passed for both complete runtime DLL sets, the system-memory and CUDA decoder paths, and mpv CUDA/D3D11 playback. Raw T58 data is under `R:\tests\results\jpeg2000_performance\3.2.6-vs-3.2.7\`; T78/T79 reports are under `R:\tests\results\jpeg2000_sysmem_pinned\`.

### AVX2 and AVX-512 experiment

The host is an AMD Ryzen 5 9600X with AVX2 and AVX-512 support. T80 extended the production `nvjpeg2k_pack.h` helper with an explicit AVX-512 mask/shift implementation and an AVX-512 non-temporal copy implementation. T23 and T80 verified byte-exact output against the scalar reference.

| Helper mode | Plane packing median (MPix/s) | Non-temporal copy median (GB/s) |
|---|---:|---:|
| Scalar | 4,545.08 | 67.96 |
| SSE2 | 29,618.45 | 66.97 |
| AVX2 | 32,487.25 | 30.11 |
| AVX-512 | 33,248.25 | 29.54 |

The AVX-512 helper is about 2.34% faster than AVX2 in this packing microbenchmark. Its non-temporal copy is 1.9% below the AVX2 copy on this CPU. T81 then measured the complete decoder on a 1920x1080 9-bit planar fixture where the CPU pack path is active:

| Runtime flags | Median FPS | FPS range | CPU s/frame | Median wall s |
|---|---:|---:|---:|---:|
| AVX2 | 38.107 | 37.915–38.722 | 0.027992 | 3.149 |
| AVX-512 | 37.302 | 36.810–37.523 | 0.028517 | 3.217 |

The current full decoder run measured -2.11% FPS and +1.88% CPU time for AVX-512 versus AVX2. The decoder therefore keeps AVX2 as its automatic default; AVX-512 remains runtime gated and can be selected explicitly for further hardware-specific experiments with `-cpuflags avx512`.

Raw T80/T81 reports are under `R:\tests\results\jpeg2000_simd\`.

### Decoder audit

The 3.2.7 decoder audit passed the registered color, ABI, fallback, resource cleanup and pool regression checks. R12 is fixed: an injected nvJPEG2000 allocator destruction failure is logged and returned by `nvjpeg2k_decode_close()` as `AVERROR_EXTERNAL`. FFmpeg may still exit 0 when `avcodec_free_context()` is used because that public helper does not expose the codec close return; T61/T82 verify the callback contract. The full audit table is in `docs/jpeg2000_decoder_audit_3.2.7.md`.

### Component Versions

- **mpv**: v0.42.0-dev-g1df7813ca.
- **FFmpeg**: n9.0.2-18-g6ea0868f / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`87e001a`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.
