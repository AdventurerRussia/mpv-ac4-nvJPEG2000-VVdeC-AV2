## v3.1.6 — Single-Sync Frame-Threaded Sysmem, NT AVX2 Copy & Overlapped Allocation

### Improvements

#### `jpeg2000_nvjpeg` Decoder Performance

- **Single-sync frame-threaded system-memory path (`sysmem_single_sync = !use_hw`)**: removes the intermediate `cuEventRecord`/`cuEventSynchronize` barrier and `dtoh_mutex` lock across `cuMemcpyDtoHAsync` + `cuEventSynchronize` for frame-threaded system-memory decoding. Each worker thread already owns its own `nvjpeg2kHandle_t`, `nvjpeg2kDecodeState_t`, non-blocking `CUstream`, `CUevent`, device buffers, and host buffers, so decode and DtoH remain strictly ordered on the per-worker stream while eliminating cross-thread PCIe/event serialization. Error-cleanup draining via `decode_pending` is preserved on every exit path.
- **Non-temporal AVX2 copy for unshifted planar output (`nvjpeg2k_copy_plane_nt`)**: switches the `shift == 0` path in `nvjpeg2k_pack_plane_data()` (e.g., `gbrp12le`, `gbrp`, `yuv420p`, `gray8`, `gray16le`) from row-by-row `memcpy` to AVX2 streaming stores (`_mm256_stream_si256` with `_mm_sfence()` for rows `>= 128` bytes), avoiding L2/L3 cache pollution across concurrent worker threads.
- **Overlapped CPU `ff_get_buffer()` with GPU `nvjpeg2kDecode()`**: on the standard system-memory path (`!use_hw && !sysmem_zc_xyz12`), invokes `ff_get_buffer()` immediately after launching asynchronous `nvjpeg2kDecode()` instead of before launch. Because `nvjpeg2kDecode()` writes into `ctx->dev_buf[]`, `frame->data[]` is untouched until after stream synchronization, overlapping CPU frame allocation with GPU decoding. On decode failure/fallback, `ff_get_buffer()` is skipped entirely.

#### Performance (RTX 4070 SUPER, driver `621.47`)

Measured on `R:\samples\jpeg2000\test_12bit_1min_144mbps.mkv` (`gbrp12le`, `1998×1080`, 12-bit, 24 fps, 144 Mbps).

**T58 A/B comparison (`3.1.5` vs `3.1.6`, 3 interleaved runs × 240 frames, median and min–max range):**

| Output | Threads | 3.1.5 FPS (range) | 3.1.6 FPS (range) | Change | Speedup |
|---|---:|---:|---:|---:|---:|
| System memory | 1 | 39.854 (39.539–39.967) | 39.781 (39.709–40.228) | -0.18% | 0.998x |
| System memory | 2 | 66.630 (65.502–66.871) | 67.492 (66.593–67.873) | +1.29% | 1.013x |
| System memory | 4 | 88.594 (88.496–89.186) | 88.856 (88.463–90.361) | +0.30% | 1.003x |
| System memory | 8 | 99.092 (97.720–99.461) | 100.334 (100.083–100.503) | +1.25% | 1.013x |
| System memory | Auto | 88.268 (86.300–89.921) | 85.623 (85.197–88.561) | -3.00% | 0.970x |
| CUDA | 1 | 34.869 (31.767–37.559) | 35.993 (30.503–36.535) | +3.22% | 1.032x |
| CUDA | 2 | 62.860 (61.697–63.915) | 63.341 (62.144–64.795) | +0.77% | 1.008x |
| CUDA | 4 | 92.700 (92.060–94.488) | 94.675 (90.703–98.320) | +2.13% | 1.021x |
| CUDA | 8 | 103.941 (101.695–106.195) | 102.784 (101.652–103.761) | -1.11% | 0.989x |
| CUDA | Auto | 95.125 (94.862–95.656) | 94.637 (92.237–96.270) | -0.51% | 0.995x |

**mpv CUDA/D3D11 playback (first 10 seconds, untimed, 4 decoder threads):**

| Version | Median speed (range) | Change |
|---|---:|---:|
| 3.1.5 | 3.112x (3.103–3.165x) | - |
| 3.1.6 | 3.117x (3.116–3.160x) | +0.16% |

**Additional 5-run interleaved system-memory verification (`3.1.5` vs `3.1.6`, 240 frames per run):**

| Threads | 3.1.5 median (range) | 3.1.6 median (range) | Change |
|---:|---:|---:|---:|
| 1 | 38.728 (32.297–39.325) | 37.308 (35.430–39.610) | -3.67% |
| 2 | 65.058 (63.158–67.682) | 64.551 (63.158–65.395) | -0.78% |
| 4 | 89.452 (85.349–92.166) | 88.626 (86.176–91.533) | -0.92% |
| 8 | 99.092 (97.879–100.125) | 100.587 (99.051–102.171) | +1.51% |
| Auto | 94.862 (90.875–97.680) | 95.163 (92.557–99.092) | +0.32% |

*Notes*: On this 144 Mbps `gbrp12le` stream, GPU decoding dominates at 1–4 threads; the consistent, repeatable gain is observed at 8 threads on system-memory output (`+1.25%` in T58 with 3/3 wins, `+1.51%` in the 5-run interleaved check). The `CUDA` and `mpv CUDA/D3D11` paths were not modified and remain within measurement noise.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — single-sync frame-threaded system-memory path, non-temporal AVX2 copy for `shift == 0` planar output, and overlapped `ff_get_buffer()` with `nvjpeg2kDecode()`.

### Verification

- **Focused tests (`T14`, `T17`, `T23`, `T57`, `T69`)**: 5 passed, 0 failed (`system-t1: max_concurrent=1`, `system-t4: max_concurrent=4`, `cuda-t4: max_concurrent=4`).
- **Full default regression suite & JPEG 2000 sample verification**: verified via `prepare_release.ps1 -Version 3.1.6`.
- **`T58` A/B performance comparison (`3.1.5` vs `3.1.6`)**: completed with full DLL runtimes.

### Component Versions

- **mpv**: v0.42.0-dev-g542483575.
- **FFmpeg**: n9.0.2-13-gb342dfbd / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`00607ca`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.
