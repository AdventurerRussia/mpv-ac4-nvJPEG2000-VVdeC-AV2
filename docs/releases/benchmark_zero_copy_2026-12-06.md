# JPEG 2000 CUDA Zero-Copy Benchmark — 2026-12-06

## Workload

- Input: `R:\samples\jpeg2000\test_12bit_1min_144mbps.mkv`
- Stream: `1998x1080`, `GBRP12LE`, 24 fps
- GPU: NVIDIA GeForce RTX 4070 SUPER
- Driver: `621.47`
- Backend: mpv `gpu-next`, Vulkan `winvk`
- Runs: three baseline and three candidate runs, 120 frames each

## Uncapped A/B result

| Build | Run FPS | Median FPS | Range |
|---|---:|---:|---:|
| Baseline | 17.91, 18.91, 19.36 | 18.91 | 17.91–19.36 |
| Candidate | 18.91, 19.28, 19.24 | 19.24 | 18.91–19.28 |

Median wall-clock throughput changed from `18.91 FPS` to `19.24 FPS`, an observed increase of approximately `1.7%`. The run-to-run spread is large enough that this should be treated as a modest measured improvement, not a universal performance guarantee.

## Nsight Systems CUDA trace

The traces used the same 60-frame workload and were captured separately from the throughput runs.

- Baseline: `186` CUDA Device-to-Host operations, `822.804 MB` total.
- Candidate: no decoder DtoH activity was observed; decoder-owned counters also emitted no DtoH/CPU-pack totals.
- Candidate retained `162.614 MB` of Host-to-Device activity associated with the rendering path and CUDA/Vulkan interop.
- Candidate CUDA trace completed successfully; WDDM-specific metrics were unavailable because administrator privileges were not granted.

## Playback/tooling notes

- PresentMon `FrameViewSDK` was found, but produced no rows in the non-administrator capture; its data is not used for the throughput conclusion.
- Nsight Systems `2025.4.1.0` was available and used for CUDA API and memory-operation tracing.
- The baseline portable player did not advertise `nvdec` for this decoder and rendered `gbrp12`; the candidate rendered `cuda[gbrp12]`.
- Correctness/sample suites remained clean: `10/10` unit tests and `29/29` sample checks passed.

## Hidden decoder memory and PCIe retest

The decoder-only A/B retest used the canonical 240-frame sample with FFmpeg
started via `Start-Process -WindowStyle Hidden`. All six runs exited with code
0.

| Path | FPS (3 runs) | Peak process RSS |
|---|---:|---:|
| GPU decode, system-memory output | 32.99, 33.10, 34.45 | 207.2, 207.7, 207.9 MB |
| CUDA zero-copy output | 33.98, 33.59, 33.69 | 162.8, 161.8, 163.0 MB |

Median peak RSS fell from 207.7 MB to 162.8 MB (about 21.6% lower). Median
throughput was 33.10 FPS versus 33.69 FPS (about 1.8% higher).

`nvidia-smi dmon -s t` was sampled during one run of each mode. The telemetry
is device-wide rather than process-specific. During the active decode window,
system-memory output showed approximately 745--754 MB/s PCIe TX, while the
CUDA zero-copy run showed approximately 30--54 MB/s TX. RX was comparable in
the active samples (roughly 180--269 MB/s versus 180--294 MB/s), so the clear
change is the removal of the large decoder-side device-to-host transfer.
