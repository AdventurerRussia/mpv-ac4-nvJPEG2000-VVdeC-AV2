# JPEG 2000 (`jpeg2000_nvjpeg`) Rejected Optimization Experiments (2026-12-20)

This note records the optimization experiments that were implemented, benchmarked with `tests/test_t58_performance_ab.ps1`, and **rejected** during the `v3.1.3` work on `R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c`.

## Environment

- **GPU**: NVIDIA GeForce RTX 4070 SUPER (driver `621.47`)
- **Input**: `M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` (`xyz12le`, `1998×1080`, 24 fps)
- **Method**: median FFmpeg `-benchmark` FPS over 3 interleaved runs × 240 frames per configuration, full portable DLL runtimes (`3.1.2` baseline ZIP vs candidate).
- **Raw logs**:
  - `tests/results/jpeg2000_performance/3.1.2-vs-3.1.3-opt12/comparison.md`
  - `tests/results/jpeg2000_performance/3.1.2-vs-3.1.3-opt123/comparison.md`
  - `tests/results/jpeg2000_performance/3.1.2-vs-3.1.3-opt1-cs/comparison.md`

---

## Summary of Experiments

| # | Experiment | Kept? | Reason |
|---|---|---|---|
| 1 | Zero-copy pooled pinned `AVFrame` output (`NVJPEG2KPinnedFramePool`) for `sysmem_gpu_xyz12` | **YES (`v3.1.3`)** | Eliminated `ff_get_buffer()` and 12.4 MiB/frame `nvjpeg2k_copy_plane_nt` CPU copy; `+6.90%` to `+14.49%` across `system t1..auto`, no regression on `CUDA`. |
| 2a | Shared-memory staging + `bar.sync 0` in `pack_xyz12` PTX kernel | **NO (reverted)** | Regressed `cuda t4` by `-4.43%` (`opt12`) and `-6.83%` (`opt123`) due to block-level barrier overhead. |
| 2b | Cache-streaming store hint `st.global.cs.u64` in `pack_xyz12` PTX kernel (without `bar.sync 0`) | **NO (reverted)** | Regressed `cuda t4` by `-3.30%` and `cuda t8` by `-1.24%` (`opt1-cs`), with no repeatable CUDA-path gain. |
| 3 | Early unlock of `dtoh_mutex` immediately after `cuEventRecord` (before `cuEventSynchronize`) | **NO (reverted)** | Reduced `system t8` from `492.813` FPS (`opt12`) to `476.190` FPS (`opt123`) and `system t4` from `413.793` to `402.685` FPS under Windows WDDM Copy Engine scheduling. |

---

## Detailed Measurements

### Experiment 2a: Shared-memory `pack_xyz12` PTX staging (`opt12`, paired with Opt 1)

Idea: stage packed 12-bit XYZ pixels through 6 KiB of shared memory per `(32, 8)` block so global stores are three contiguous 256-byte coalesced warp writes instead of stride-24 `u64` writes.

Result (`3.1.2-vs-3.1.3-opt12`, median FPS):

| Output | Threads | 3.1.2 FPS | Opt 1+2 FPS | Change |
|---|---:|---:|---:|---:|
| System memory | 1 | 176.211 | 186.191 | +5.66% |
| System memory | 2 | 275.545 | 304.956 | +10.67% |
| System memory | 4 | 406.780 | 413.793 | +1.72% |
| System memory | 8 | 435.572 | 492.813 | +13.14% |
| System memory | Auto | 458.015 | 508.475 | +11.02% |
| CUDA | 1 | 214.286 | 216.022 | +0.81% |
| CUDA | 2 | 349.345 | 360.360 | +3.15% |
| CUDA | 4 | 529.801 | **506.329** | **-4.43%** |
| CUDA | 8 | 592.593 | 598.504 | +1.00% |
| CUDA | Auto | 566.038 | 563.380 | -0.47% |
| mpv CUDA/D3D11 | 4 | 5.289x | 5.332x | +0.81% |

**Conclusion**: The `cuda t4` path does not touch `NVJPEG2KPinnedFramePool` or `dtoh_mutex`, so the `-4.43%` regression points directly to `pack_xyz12` barrier overhead (`bar.sync 0`) and extra instruction count relative to the small share of frame time spent in `pack_xyz12`.

---

### Experiment 3: Early `dtoh_mutex` unlock before `cuEventSynchronize` (`opt123`)

Idea: hold `dtoh_mutex` only around `cuMemcpyDtoHAsync()` + `cuEventRecord()` so the next frame thread can enqueue its DMA command before the previous thread wakes from `cuEventSynchronize()`.

Result (`3.1.2-vs-3.1.3-opt123`, median FPS):

| Output | Threads | 3.1.2 FPS | Opt 1+2+3 FPS | Change |
|---|---:|---:|---:|---:|
| System memory | 1 | 164.046 | 183.486 | +11.85% |
| System memory | 2 | 274.914 | 304.569 | +10.79% |
| System memory | 4 | 418.118 | **402.685** | **-3.69%** |
| System memory | 8 | 442.804 | 476.190 | +7.54% |
| System memory | Auto | 467.836 | 510.638 | +9.15% |
| CUDA | 4 | 533.333 | **496.894** | **-6.83%** |
| mpv CUDA/D3D11 | 4 | 5.414x | 5.380x | -0.63% |

**Conclusion**: Consistent with the `v3.1.2` finding (where a separate `d2h_stream` without full phase separation dropped to ~196–200 FPS), Windows WDDM Copy Engine scheduling performs better when each thread completes its DtoH transfer before the next thread enters the transfer phase. Keep `dtoh_mutex` held across `cuMemcpyDtoHAsync` + `cuEventRecord` + `cuEventSynchronize`.

---

### Experiment 2b: `st.global.cs.u64` cache-streaming stores without `bar.sync 0` (`opt1-cs`)

Idea: keep the original `pack_xyz12` structure (no shared memory, no barrier) and change only `st.global.u64` to `st.global.cs.u64` to avoid L2 write-allocate pollution.

Result (`3.1.2-vs-3.1.3-opt1-cs`, median FPS):

| Output | Threads | 3.1.2 FPS | Opt 1+cs FPS | Change |
|---|---:|---:|---:|---:|
| System memory | 1 | 176.471 | 182.371 | +3.34% |
| System memory | 2 | 276.180 | 298.879 | +8.22% |
| System memory | 4 | 425.532 | 453.686 | +6.62% |
| System memory | 8 | 442.804 | 519.481 | +17.32% |
| System memory | Auto | 478.088 | 501.044 | +4.80% |
| CUDA | 1 | 214.861 | 215.633 | +0.36% |
| CUDA | 2 | 355.556 | 355.030 | -0.15% |
| CUDA | 4 | 546.697 | **528.634** | **-3.30%** |
| CUDA | 8 | 601.504 | 594.059 | -1.24% |
| CUDA | Auto | 570.071 | 571.429 | +0.24% |
| mpv CUDA/D3D11 | 4 | 5.461x | 5.384x | -1.41% |

**Conclusion**: Reverted `st.global.cs.u64` back to `st.global.u64` so `v3.1.3` ships only the clean, strictly beneficial zero-copy pooled pinned `AVFrame` optimization (Opt 1).
