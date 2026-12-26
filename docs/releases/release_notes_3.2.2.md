## v3.2.2 — mpv 0.42.0 upstream update

### Improvements

- Updated the maintained mpv source from `fc265aa34` to `1df7813ca` on top of upstream `b7b815eabe3beb235afb02a209cd080a5053eca3`.
- Included 260 upstream mpv commits covering gpu-next renderer refactoring, libmpv renderer selection, embedded ICC handling, presentation timing, VRR, D3D11 timing, Vulkan queue handling, Windows window lifecycle fixes, Matroska buffer handling, disc aspect ratio propagation, and current documentation and CI updates.
- Preserved the five project patches for libvvdec priority, nvJPEG2000 zero-copy negotiation, NVAPI power profile persistence, AV2 timing and CUDA–D3D11 interop.
- Updated the patch-chain instructions and README checkout base to the reviewed upstream commit.
- Updated T72 to follow upstream's move of the gpu-next renderer implementation to `video/out/gpu_next/video.c`.

### Verification

- Reconfigured and rebuilt mpv with CUDA hwaccel, CUDA graphics interop, D3D11, Vulkan and the project FFmpeg libraries.
- Confirmed the production and portable `mpv.exe` files are identical.
- Full default regression suite: `63 PASSED, 0 FAILED, 0 SKIPPED`.
- Final smoke suite: T25, T30 and T72 all passed.
- T25 verified CUDA → D3D11 `cuda[gbrp12]` playback with 48 frames and zero decoder DtoH/CPU-pack work.
- T30 verified JPEG 2000, VVC through libvvdec and AV2 playback with 12 frames each.
- T71 passed all 9 CUDA–D3D11 fault checks.
- T72 verified CUDA `repr.bits=16/16/0`, software `repr.bits=16/12/4`, bright XYZ12 samples up to 4095, zero same-path noise and a CUDA/software maximum delta of 38 within the measured tolerance of 40.
- Runtime import audit passed for all 55 scanned PE files.
- Release source guard, build provenance, package payload and archive integrity checks passed during release preparation.

### Component Versions

- **mpv**: v0.42.0-dev-g1df7813ca.
- **FFmpeg**: n9.0.2-15-gf9fb208a / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`87e001a`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.

### Build Artifact

- Portable `mpv.exe` SHA-256: `E787A06C1FC2D3B6C814C86425B423F7B1B6612B7B5CF723FA747E82991D5DA4`.