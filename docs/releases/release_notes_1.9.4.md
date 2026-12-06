## v1.9.4 — JPEG 2000 Audit Fixes, Zero-Copy Color Correctness, and Differential Test Suite

### Bug Fixes

#### CUDA zero-copy JPEG 2000 output (`GBRP12LE` plane mapping)

- Fixed RGB component-to-plane mapping in the CUDA hardware-frame branch of `nvjpeg2kdec.c` for `GBRP12LE` output.
- Previously, components `0, 1, 2` (`R, G, B`) were written linearly into `frame->data[0..2]` (`G, B, R`), causing channel rotation (`hw plane0 == sys plane2`, `hw plane1 == sys plane0`, `hw plane2 == sys plane1`).
- The CUDA branch now writes through `frame->data[plane_map[c]]` and `frame->linesize[plane_map[c]]` (`plane_map={2,0,1}`), matching the system-memory reference path byte-for-byte.

#### Gray + alpha streams (`YA8` / `YA16LE`)

- Disabled unsupported GPU packing for packed interleaved `YA8` and `YA16LE` formats in `select_pixel_format()` (returning `AV_PIX_FMT_NONE` when `ncomp == 2`), since `pack_plane()` only targets planar destinations.
- Two-component gray + alpha streams now route cleanly to the native software `jpeg2000` fallback instead of entering the planar CUDA packing path.

#### Sticky fallback signatures

- Expanded `NVJPEG2KStreamSignature` to store and compare `sub_x[4]` and `sub_y[4]` across all four supported component slots.
- Previously, only component-0 subsampling was tracked, which could reuse stale sticky fallback decisions when chroma subsampling changed on components 1 or 2.

### Improvements

#### Zero-copy and differential JPEG 2000 test coverage

- Expanded `tests/test_t14_zero_copy.ps1` to verify:
  - 1-frame byte-exact `GBRP12LE` plane parity against system-memory output;
  - 24-frame CUDA `AVHWFramesContext` pool reuse with zero `DtoH`/`CPU-pack` transfers on the CUDA-context decoder instance (`nvjpeg2k: transfer counters` absent);
  - 6-frame SHA-256 `framehash` parity between `hwdownload,format=gbrp12le` and system-memory decoding;
  - graceful fallback under `-hwaccel cuda` for non-`GBRP12LE` streams (`test_yuv420.mkv`) and mid-stream resolution changes (`seq_res_change.j2k`).
- Added `tests/test_t15_differential.ps1` and integrated it into `agent/run_all_tests.ps1`:
  - synthetic lossless (5-3) parity via `opj_compress` across even/odd dimensions, 8/16-bit RGB/Gray, multi-tile (`-t 64,64`), and non-zero canvas offsets (`-d 17,23`);
  - sample PSNR verification against native `jpeg2000` using `setparams` metadata normalization (`79.71–86.39 dB` across tested samples);
  - truncated and header-corrupted bitstream crash-resilience checks.

#### Build, patch synchronization, and repository cleanup

- Fixed `agent/update_nvjpeg_patch.ps1` so generated `patches/ffmpeg-9.0.2-nvjpeg2k.patch` diffs and `src/nvjpeg2k*` are persisted to both the local tree and `mpv-ac4-repo/`.
- Improved `agent/msys.ps1` to temporarily stage GCC/UCRT child-process runtime DLLs beside `cc1.exe`, `collect2.exe`, `as.exe`, and `ld.exe` on Windows.
- Organized `mpv-ac4-repo/` by moving `release_notes_v1.5.0.md` and `release_notes_v1.6.0.md` into `docs/releases/`, removing the obsolete `patches/ffmpeg-7.1-ac4.patch` (and its stale reference in `README.md`), and synchronizing `src/libdav2d.c` and `src/ac4_parser.c` with `src/ffmpeg-upstream/`.

### Verification

- Full regression suite (`agent/run_all_tests.ps1`): `12 passed, 0 failed` (`T01`–`T13`, `test_t14_zero_copy`, and `test_t15_differential` with `20/20` checks).
- Sample verification (`agent/test_samples_nvjpeg.ps1`): `29 passed` (`25` GPU paths and `4` software fallbacks), `0 failed`.
- No performance claims are made by this release without new benchmark measurements.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — zero-copy `GBRP12LE` plane mapping, `YA` software fallback, and full-component subsampling signatures.

### Component Versions

- **mpv**: `v0.42.0-dev`
- **FFmpeg**: `n9.0.2`
- **nvJPEG2000**: `0.12.0.58`
- **VVdeC**: `3.4.0-dev`
- **libdav2d**: bundled AV2 decoder integration
