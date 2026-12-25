## v3.1.5 — Pinned Frame Pool Safety, 256 MiB Cap, and Hardware Review Fixes

### Bug Fixes

#### `jpeg2000_nvjpeg` Pinned Frame Pool (`NVJPEG2KPinnedFramePool`)

- **Retain primary CUDA context while pooled frames are alive (H2 fix)**: previously, `avcodec_free_context()` released the decoder's primary CUDA context even when decoded `XYZ12LE` frames were still held by the caller. On RTX 4070 SUPER (driver `621.47`), calling `cuMemFreeHost()` on those outlived frames returned `CUDA_ERROR_INVALID_VALUE` (`1`) on every frame (`free_errors=4/4`). The pool now retains its own reference to the primary CUDA context (when `owns_cuda_ctx` is set) and releases it in `nvjpeg2k_pinned_frame_pool_free()` only after all pooled buffers are freed (unless `retain_on_error` is set). Verified: `primary_ctx active=1` after `avcodec_free_context()` and `free_errors=0` across all outlived frames released from a foreign thread with no current CUDA context.
- **256 MiB pool byte cap (H3 fix)**: adds `NVJPEG2K_PINNED_FRAME_POOL_MAX_BYTES` (`256 MiB`) alongside the 32-slot limit and tracks `total_bytes` in `NVJPEG2KPinnedFramePool`. When a returned frame would exceed either cap, it is freed immediately via `cuMemFreeHost()`. On 40 in-flight DCP `XYZ12LE` frames, idle pooled pinned memory dropped from `32` slots (`398.5 MiB`) to `20` slots (`249.2 MiB`).
- **`cuDevicePrimaryCtxSetFlags` return-code logging (H5 hygiene)**: checks the return value of `cuDevicePrimaryCtxSetFlags_v2()` and logs non-`CUDA_SUCCESS` codes at `AV_LOG_VERBOSE`.

### Tests Added

- **`tests/test_t69_pinned_frame_pool.c` (H4)**: GPU-free unit test registered in `agent/run_all_tests.ps1` covering 64 KiB rounding, exact pointer reuse, 32-slot cap overflow, 256 MiB byte cap overflow, best-fit selection, `closed=1` teardown with outlived frames, `retain_on_error=1` leak safety, 8-thread concurrent alloc/release stress with double-free detection, primary-context retain/release, and single `FreeLibrary()` on final unref.

### Hardware Review Summary (H1–H10, RTX 4070 SUPER, driver `621.47`)

- **H1 (`cuMemFreeHost` without current CUDA context)**: `NOT REPRODUCED` while primary context is active (`free_errors=0` across 8/8 foreign-thread frees with `cur_ctx=NULL`).
- **H2 (frames outlive decoder)**: `CONFIRMED` before fix (`free_r=1`, `free_errors=4/4`), fixed in `v3.1.5` (`free_r=0`, `free_errors=0`).
- **H3 (unbounded pool retention)**: `CONFIRMED (low)` before fix (`32` slots / `398.5 MiB`), capped at `256 MiB` in `v3.1.5`.
- **H4 (missing unit test)**: `CONFIRMED`, fixed by adding `tests/test_t69_pinned_frame_pool.c`.
- **H5 (`PrimaryCtxSetFlags` ignored)**: `NOT REPRODUCED` on driver `621.47` (returns `0` both inactive and active); verbose error logging added.
- **H6 (T58 statistical check)**: measured across 10 interleaved runs (`3.1.2` vs `3.1.5`); see `docs/review_3.1.2_3.1.3_results_2026-12-25.md`.
- **H7 (planar `gbrp12le` zero-copy evaluation)**: `test_12bit_1min_144mbps.mkv` measured at `23.97` / `88.92` / `99.88` FPS for `system t1/t4/t8`; not converted since decoding dominates frame time.
- **H8 (pool buffer content & padding)**: `PASS` — 240-frame DCP `XYZ12LE` `framemd5` exact match (`t1 == t4`), 24-frame `rgb48le` and `yuv444p16le` exact match, `linesize[0] = 12032` (`% 256 == 0`), `0/64` nonzero padding bytes before and after reuse.
- **H9 (`retain_on_error` safety)**: `PASS` — injected DtoH failure (`719`) sets `retain_on_error=1`, post-error decode falls back cleanly to software, held frame is not freed (`free_delta=0`), close succeeds with `free_errors=0`.
- **H10 (`compute-sanitizer`)**: `NEED-INFO` — `compute-sanitizer.exe` is not installed in this environment.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — retain primary CUDA context in `NVJPEG2KPinnedFramePool`, cap pool at `256 MiB`, and log non-zero `cuDevicePrimaryCtxSetFlags` status.

### Verification

- **Full default regression suite**: 58 passed (including new `T69`), 0 failed, 0 skipped.
- **JPEG 2000 sample verification**: 29 passed (25 clean, 4 expected NLT warnings), 0 failed.
- **Release preflight**: 35/35 checks passed; 55 PE files passed runtime DLL import audit.
- **H1/H2/H3/H5/H8/H9 hardware probe**: before/after logs saved under `tests/results/review_3.1.2_3.1.3/`.
- **240-frame DCP `XYZ12LE` `framemd5`**: byte-exact match (`t1 == t4`).

#### Performance (10-Run T58, RTX 4070 SUPER, driver `621.47`)

Measured with `tests/test_t58_performance_ab.ps1` (`3.1.2` vs `3.1.5`, `-Runs 10`, 240 frames per run) on `M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` (`xyz12le`, `1998×1080`, 24 fps). Showing median [Q1–Q3 IQR] and two-sided Mann–Whitney U `p`-value.

| Output | Threads | 3.1.2 median [Q1–Q3] | 3.1.5 median [Q1–Q3] | Change | p (MWU) | Verdict |
|---|---:|---:|---:|---:|---:|---|
| System memory | 1 | 177.976 [177.778–178.042] | 197.613 [197.044–197.694] | +11.03% | 0.0002 | significantly faster |
| System memory | 2 | 288.462 [287.081–288.809] | 318.725 [317.881–321.716] | +10.49% | 0.0002 | significantly faster |
| System memory | 4 | 425.155 [420.315–435.572] | 484.851 [480.962–487.805] | +14.04% | 0.0002 | significantly faster |
| System memory | 8 | 453.686 [451.128–454.545] | 547.321 [544.218–554.273] | +20.64% | 0.0002 | significantly faster |
| System memory | Auto | 474.778 [468.750–477.137] | 535.714 [533.333–544.218] | +12.83% | 0.0002 | significantly faster |
| CUDA | 1 | 214.478 [214.286–214.669] | 219.478 [218.380–219.982] | +2.33% | 0.0002 | significantly faster |
| CUDA | 2 | 357.676 [356.083–358.744] | 359.013 [358.209–359.820] | +0.37% | 0.0539 | no significant diff |
| CUDA | 4 | 538.117 [536.913–540.541] | 539.329 [536.913–546.697] | +0.23% | 0.4963 | no significant diff |
| CUDA | 8 | 601.504 [598.504–604.534] | 597.029 [591.133–603.015] | -0.74% | 0.4963 | no significant diff |
| CUDA | Auto | 569.396 [566.038–576.923] | 574.871 [571.429–583.942] | +0.96% | 0.1988 | no significant diff |
| mpv CUDA/D3D11 | 4 | 5.431x [5.415–5.457] | 5.440x [5.395–5.475] | +0.16% | 0.6501 | no significant diff |

### Component Versions

- **mpv**: v0.42.0-dev-g542483575.
- **FFmpeg**: n9.0.2-12-g554b2c74 / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`00607ca`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.
