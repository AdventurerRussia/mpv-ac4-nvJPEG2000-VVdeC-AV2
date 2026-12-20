## v3.1.3 — Zero-Copy Pooled Pinned Output for DCP XYZ12LE

### Improvements

#### `jpeg2000_nvjpeg` Decoder Performance

- **Zero-copy pooled pinned `AVFrame` output (`NVJPEG2KPinnedFramePool`)**: adds a shared, thread-safe pinned host buffer pool on `NVJPEG2KThreadState` for packed `XYZ12LE` system-memory decoding (`sysmem_gpu_xyz12`). Instead of decoding into a reusable `sysmem_packed_host` buffer, calling `ff_get_buffer()`, and copying ~12.4 MiB per frame via `nvjpeg2k_copy_plane_nt()`, the decoder now runs `cuMemcpyDtoHAsync()` directly into a pooled pinned `AVBufferRef` returned as `frame->buf[0]` / `frame->data[0]` (with 256-byte-aligned `linesize[0]` and zeroed `AV_INPUT_BUFFER_PADDING_SIZE` tail). This eliminates ~24.8 MiB/frame of host DRAM copy traffic while falling back automatically to the existing copy path if pooled allocation fails.
- **Lifetime & sync-failure safety**: each pooled frame holds an `AVBufferRef` lease on the pool (and the pool holds its own `nvcuda.dll` reference until all outstanding frames are released). On persistent CUDA synchronization failure, `retain_on_error` keeps potentially in-flight pinned buffers alive until process teardown.

#### Rejected Experiments (A/B Verified)

- **Shared-memory `pack_xyz12` PTX staging with `bar.sync 0`**: regressed `cuda t4` by 4.4–6.8% on RTX 4070 SUPER due to barrier overhead and was reverted.
- **Releasing `dtoh_mutex` before `cuEventSynchronize`**: regressed `system t8` from 492.813 to 476.190 FPS under WDDM Copy Engine scheduling and was reverted.
- **Cache-streaming `st.global.cs.u64` in `pack_xyz12`**: did not improve CUDA output throughput (`cuda t4` -3.30% in the measured A/B run) and was reverted.

#### Performance (RTX 4070 SUPER, driver 621.47)

Measured with `tests/test_t58_performance_ab.ps1` (`3.1.2` vs `3.1.3`) on `M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` (`xyz12le`, 1998×1080, 24 fps), median of 3 runs × 240 frames (min–max in parentheses).

| Output | Threads | 3.1.2 FPS (range) | 3.1.3 FPS (range) | Change | Speedup |
|---|---:|---:|---:|---:|---:|
| System memory | 1 | 176.082 (171.920–176.861) | 188.235 (188.088–189.125) | +6.90% | 1.069x |
| System memory | 2 | 281.690 (281.360–282.353) | 305.344 (304.183–306.122) | +8.40% | 1.084x |
| System memory | 4 | 419.580 (416.667–422.535) | 455.408 (453.686–456.274) | +8.54% | 1.085x |
| System memory | 8 | 433.996 (420.315–437.956) | 496.894 (495.868–515.021) | +14.49% | 1.145x |
| System memory | Auto | 459.770 (445.269–486.815) | 510.638 (470.588–518.359) | +11.06% | 1.111x |
| CUDA | 1 | 205.479 (194.963–209.974) | 195.440 (193.392–206.009) | -4.89% | 0.951x |
| CUDA | 2 | 351.906 (348.331–357.675) | 349.345 (332.871–349.854) | -0.73% | 0.993x |
| CUDA | 4 | 534.521 (528.634–539.326) | 528.634 (527.473–533.333) | -1.10% | 0.989x |
| CUDA | 8 | 597.015 (592.593–600.000) | 597.015 (589.681–598.504) | 0.00% | 1.000x |
| CUDA | Auto | 578.313 (572.792–583.942) | 576.923 (560.748–581.114) | -0.24% | 0.998x |

mpv CUDA/D3D11 playback (first 10 seconds, untimed, 4 decoder threads):

| Version | Median speed (range) | Change |
|---|---:|---:|
| 3.1.2 | 5.323x (5.314–5.459x) | - |
| 3.1.3 | 5.404x (5.293–5.418x) | +1.52% |

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — zero-copy pooled pinned `AVFrame` output for packed `XYZ12LE` system-memory decoding.

### Verification

- **Full default regression suite**: 57 passed, 0 failed, 0 skipped.
- **JPEG 2000 sample verification**: 29 passed (25 without errors, 4 with expected NLT warnings), 0 failed.
- **Release preflight**: 35/35 checks passed.
- **24-frame DCP `XYZ12LE` `framemd5`**: byte-exact match across `t1`, `t4`, and `hwaccel cuda -> xyz12le`.
- **`T58` A/B performance comparison (`3.1.2` vs `3.1.3`)**: passed with full DLL runtimes.

### Component Versions

- **mpv**: v0.42.0-dev-g542483575.
- **FFmpeg**: n9.0.2-10-g76e7e89b / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`00607ca`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.
