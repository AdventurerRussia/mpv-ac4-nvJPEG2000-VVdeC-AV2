## v2.4.0 — CUDA–D3D11 Interop Hardening

### Improvements

#### CUDA–D3D11 interop

- Add the native mpv CUDA–D3D11 hardware-decoding path for `gpu-next` with shared D3D11 textures registered through CUDA graphics interop.
- Enable the D3D11 backend when `cuda-interop` is available and keep the common CUDA hardware-decoder path shared with the OpenGL and Vulkan backends.
- Harden D3D11 resource ownership: returned device and resource handles are reference-counted, released on every exit path, and kept marked as shared for CUDA registration.
- Propagate wait and copy failures, preserve mapped-resource state for retry, drain earlier CUDA copies before releasing their source frame, and make teardown conditional on a successful CUDA context push.
- Validate the display/decode-device relationship and clean up partially initialized CUDA/D3D11 resources without leaving registered graphics handles behind.

#### Regression coverage

- Add T25 hidden NVIDIA integration coverage for a 10-second `jpeg2000_nvjpeg` playback through `cuda[gbrp12]` and D3D11, including zero DtoH/CPU-pack and balanced map/copy/unmap checks.
- Add T31 source-level checks for D3D11 ownership, shared-resource flags, mapped-error recovery, initialization cleanup, stream synchronization, and context-safe teardown.
- Retain the fault-injection diagnostic used to exercise failed unmap, failed mapping, context-push, and copy-error recovery paths. The diagnostic is not part of the portable player archive.

### Verification

- Standard regression runner: `41 PASSED, 0 FAILED, 0 SKIPPED`.
- JPEG 2000 sample verification: `29 PASSED, 0 FAILED` (25 without errors and 4 with expected NLT warnings).
- Runtime DLL audit: 55 PE files inspected; all non-system imports resolved.
- T25 CUDA–D3D11 interop: passed with exit code 0.
- T31 CUDA–D3D11 audit: 0 failures, passed with exit code 0.
- The saved runtime trace confirms `cuD3D11GetDevices`, `cuGraphicsD3D11RegisterResource`, `cuda[gbrp12]`, successful playback, and balanced CUDA map/copy/unmap operations without DtoH or CPU-pack fallback evidence.

### Patches Updated

- `patches/mpv-0.42.0-cuda-d3d11-interop.patch` — native D3D11 CUDA interop backend and resource-lifetime/error-path hardening.

### Component Versions

- **mpv**: `v0.42.0-dev`
- **FFmpeg**: `n9.0.2` with the project decoder patches
- **nvJPEG2000**: `0.12.0`
- **VVdeC**: bundled project integration
- **libdav2d**: bundled AV2 decoder integration
- **libplacebo**: `7.387.0`
- **libass**: `0.17.4`
