## v1.9.2 — CUDA Zero-Copy JPEG 2000 Output

### New Features

#### `jpeg2000_nvjpeg` CUDA output

- Added a CUDA hardware-frame path for the DCP target format `GBRP12LE`.
- The decoder uses the CUDA context supplied by FFmpeg/mpv and writes nvJPEG2000 output directly into CUDA frame planes.
- The existing system-memory decode path remains available as the fallback when CUDA output is unavailable or unsupported.

#### mpv Vulkan interop

- Added `jpeg2000` to mpv's default CUDA hardware-decoder whitelist.
- Verified direct `cuda[gbrp12]` presentation through `gpu-next` with Vulkan on the canonical reference sample.

### Verification

- Unit/regression suite: `11 PASSED, 0 FAILED`, including the real CUDA zero-copy integration test `test_t14_zero_copy.ps1`.
- Sample verification suite: `29 PASSED, 0 FAILED` (`25 GPU`, `4 software fallback`).
- Canonical sample: `1998x1080`, `GBRP12LE`, 24 fps, approximately 157 Mb/s overall bitrate.
- Integration command used `--vo=gpu-next --gpu-api=vulkan --gpu-context=winvk --hwdec=nvdec`.
- No DtoH or CPU-pack counter output was observed on the confirmed CUDA zero-copy run.

#### Performance (NVIDIA GeForce RTX 4070 SUPER)

| Metric | System-memory output | CUDA zero-copy | Change |
|---|---:|---:|---:|
| Median FPS | 33.10 | 33.69 | +1.8% |
| Median peak process RSS | 207.7 MB | 162.8 MB | -21.6% |
| Active PCIe TX sample | 745–754 MB/s | 30–54 MB/s | approximately -93% |

PCIe readings are device-wide `nvidia-smi dmon` telemetry, not process-specific.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — CUDA hwcontext and zero-copy nvJPEG2000 output.
- `patches/mpv-0.42.0-nvjpeg2k-zero-copy.patch` — enables `jpeg2000` in the default CUDA hwdec whitelist.

### Component Versions

- **mpv**: `0.42.0-dev`
- **FFmpeg**: `n9.0.2`
- **AC-4 decoder**: custom FFmpeg decoder with Dolby Atmos/immersive-audio parsing
- **libass**: bundled subtitle renderer
- **nvJPEG2000**: `0.12.0` runtime
- **CUDA**: NVIDIA CUDA Driver API runtime via `nvcuda.dll`
- **libvvdec / VVdeC**: `v3.4.0-dev`
- **libdav2d / dav2d**: bundled AV2 software decoder
- **libplacebo**: `v7.387.0`
- **Vulkan**: bundled Vulkan loader and `gpu-next` interop path
- **NVIDIA driver used for verification**: `621.47`
