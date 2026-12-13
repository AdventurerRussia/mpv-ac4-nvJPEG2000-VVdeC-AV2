## v2.7.0 — JPEG 2000 Decoder Audit & Regression Fixes

### Bug Fixes

#### nvJPEG2000 Decoder Correctness & Threading
- Fix `set_color_metadata()` handling for 2-component monochrome+alpha streams (`AV_PIX_FMT_YA8`, `AV_PIX_FMT_YA16LE`): `ncomp == 2` now takes the monochrome branch alongside `ncomp == 1` on both CUDA (`use_hw == 1`) and system-memory (`use_hw == 0`) paths, preserving `AVCOL_RANGE_JPEG` defaults, `AVCOL_SPC_UNSPECIFIED`, `AVCHROMA_LOC_UNSPECIFIED`, and `AVCOL_TRC_IEC61966_2_1` for `NVJPEG2K_COLORSPACE_GRAY`.
- Unref stale `avctx->hw_frames_ctx` in `sw_fallback()` and when `ff_get_format()` selects a non-CUDA pixel format, preventing a software `avctx->pix_fmt` from retaining a dangling CUDA `AVHWFramesContext`.
- Update `attach_jp2_icc_profile()` with `find_jp2_box_next()` to scan all `colr` boxes inside `jp2h` instead of stopping at the first one, preserving restricted ICC profiles (`METH=2`) that follow an enumerated `colr` box (`METH=1`).
- Zero-initialize `pixel_data[MAX_COMPONENTS]` and `pitch_arr[MAX_COMPONENTS]` before calling `nvjpeg2kDecode()` so unused entries (`ncomp..3`) are `NULL` with `0` pitch as required by `nvjpeg2k.h`.
- Set `avctx->bits_per_raw_sample` before `ff_thread_finish_setup(avctx)` on the CUDA zero-copy path and propagate `unsupported_sig`, `has_unsupported_sig`, and `force_sw` in `nvjpeg2k_update_thread_context()`.

### Verification
- Added `tests/test_t55_audit_regressions.c` covering `YA8` monochrome+alpha colorimetry (system memory and CUDA), `avctx->hw_frames_ctx` cleanup on `sw_fallback()` and `get_format` software fallback, and multi-`colr` JP2 ICC profile preservation.
- Full regression suite (`agent/run_all_tests.ps1`): **47 PASSED, 0 FAILED, 0 SKIPPED** (32 C suites including `T34` and `T55`, plus 15 integration, differential `T15`, D3D11 interop `T25`/`T31`/`T33`, `T48` CUDA format matrix, and `T54` frame-threading suites).

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — Includes all v2.7.0 `nvjpeg2kdec.c` audit fixes (`YA8`/`YA16LE` colorimetry, `hw_frames_ctx` cleanup, multi-`colr` ICC scanning, `nvjpeg2kImage_t` initialization, and frame-threading state propagation).

### Component Versions

- **mpv**: v0.42.0-dev-gd62a98e24-dirty
- **FFmpeg**: n9.0.2-6-g0d0654b1
- **nvJPEG2000**: 0.12.0
- **libplacebo**: v7.387.0
