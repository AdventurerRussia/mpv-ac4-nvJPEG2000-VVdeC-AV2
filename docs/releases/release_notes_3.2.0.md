## v3.2.0 — XYZ12 CUDA–D3D11 Correctness and Patch Separation

### Improvements

#### CUDA–D3D11 XYZ12 presentation

- Corrected the CUDA XYZ12 to RGBA64 mapper metadata before `vo_gpu_next` consumes the frame. CUDA output now reports `sample_depth=16`, `color_depth=16`, and `bit_shift=0`; software XYZ12 remains `16/12/4`.
- Removed the unintended `4096 / 4095 = 1.0002288818359375` 12-bit-to-16-bit multiplier from the CUDA presentation path.
- Kept the GPU conversion kernel's full 16-bit expansion and alpha encoding unchanged.

#### AV2 patch organization

- Published the AV2 demux and timing changes in `patches/mpv-0.42.0-av2.patch`.
- Removed AV2 demux/timing hunks from `patches/mpv-0.42.0-cuda-d3d11-interop.patch` so the CUDA–D3D11 patch has one focused responsibility.
- Added patch-chain and mirror-scope checks for the separated AV2 and CUDA–D3D11 patches.
- Removed the obsolete AC4 FFmpeg patch from the project and release source archives.

### Verification

- T72 fixed CUDA/software XYZ12 screenshot parity: software/software noise `0`, CUDA/CUDA noise `0`, CUDA/software maximum delta `38`, calibrated threshold `40`, pixel verdict `PASS`.
- T72 fixture brightness: 45 samples at or above 4000, 36 samples at or above 4090, maximum 12-bit sample `4095`.
- T72 unfixed executable: CUDA `repr.bits=16/12/4`, shader multiplier present, fixed-reference pixel delta `33` with an 8-LSB same-path threshold, pixel verdict `FAIL`.
- T73 AV2 patch separation: `PASS`.
- T74 nine-patch scope and mirror parity: `PASS`.
- Full default regression suite: `63 PASSED, 0 FAILED, 0 SKIPPED`.

### Component Versions

- **mpv**: v0.42.0-dev-gfc265aa34.
- **FFmpeg**: n9.0.2-15-gf9fb208a / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`00607ca`).
- **libdav2d**: 0.0.1 (API 1.0.0; refreshed from the current dav2d archive).
- **yt-dlp**: 2026.12.12.
