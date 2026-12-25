# Review 3.1.2 / 3.1.3 Hypotheses — Hardware Verification Results (2026-12-25)

Tested against `R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c` (starting at `a1fe362b`, fixed in `554b2c74` / `v3.1.5`) on:
- **GPU**: NVIDIA GeForce RTX 4070 SUPER, driver `621.47`
- **OS**: Windows x64
- **DCP Fixture**: `M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` (`xyz12le`, `1998×1080`, 24 fps)
- **Planar Fixture**: `R:\samples\jpeg2000\test_12bit_1min_144mbps.mkv` (`gbrp12le`, `1998×1080`, 24 fps)

## Final Summary Table

| # | Hypothesis | Status | Evidence | Fix |
|---|---|---|---|---|
| H1 | `cuMemFreeHost` without current CUDA context | `NOT REPRODUCED` | `tests/results/review_3.1.2_3.1.3/probe_h1_h2_h3_h5_h9.log`: 8/8 foreign-thread `MemFreeHost` calls with `cur_ctx=NULL` returned `free_r=0` while primary ctx was active. | None needed (covered by H2 fix when ctx outlives decoder). |
| H2 | Frames outlive decoder | `CONFIRMED` | Before fix (`probe_h1_h2_h3_h5_h9.log`): `primary_ctx active=0` after close, 4/4 `MemFreeHost` returned `1` (`CUDA_ERROR_INVALID_VALUE`). After fix (`probe_after_fix.log`): `primary_ctx active=1`, 4/4 `MemFreeHost` returned `0`. | `nvjpeg2kdec.c` (`554b2c74`): retain primary CUDA context in `NVJPEG2KPinnedFramePool` and release in `nvjpeg2k_pinned_frame_pool_free()`. |
| H3 | Pool does not shrink / holds up to 32 slots | `CONFIRMED (low)` | Before fix: 40 in-flight DCP frames left `32` slots / `417,816,576` B (~398.5 MiB) idle. After fix: capped at `20` slots / `261,316,608` B (~249.2 MiB). | `nvjpeg2kdec.c` (`554b2c74`): add `NVJPEG2K_PINNED_FRAME_POOL_MAX_BYTES = 256 MiB` and track `total_bytes`. |
| H4 | No unit test for pinned frame pool | `CONFIRMED` | `tests/` previously had no `PinnedFramePool` test. | Added `tests/test_t69_pinned_frame_pool.c` and registered in `agent/run_all_tests.ps1` (PASS). |
| H5 | `PrimaryCtxSetFlags` return value ignored | `NOT REPRODUCED` | `probe_h1_h2_h3_h5_h9.log`: `cuDevicePrimaryCtxSetFlags_v2` returned `0` both when inactive and active on driver `621.47`. | `nvjpeg2kdec.c` (`554b2c74`): added verbose log on non-`CUDA_SUCCESS`. |
| H6 | Claimed numbers within noise | `CONFIRMED` (for small `CUDA` / `mpv` deltas) | 10-run interleaved T58 (`tests/results/review_3.1.2_3.1.3/t58_10runs_3.1.2-vs-3.1.5/`): all `system` modes and `cuda t1` are statistically significantly faster (`p=0.0002`, MWU); `cuda t2/t4/t8/auto` and `mpv CUDA/D3D11` show no significant difference. | Updated `docs/releases/release_notes_3.1.5.md` with median, IQR, and MWU `p`-values. |
| H7 | Planar formats without zero-copy | `NOT REPRODUCED` (not implemented) | `test_12bit_1min_144mbps.mkv` (`gbrp12le`, 240 frames): `system t1` `rtime=10.011s` (23.97 FPS), `t4` `2.699s` (88.92 FPS), `t8` `2.403s` (99.88 FPS). Decoding dominates frame time. | No change. |
| H8 | Pool buffer content & padding correctness | `NOT REPRODUCED` | 240-frame DCP `XYZ12LE` `framemd5` exact match (`t1 == t4`), 24-frame `rgb48le` and `yuv444p16le` exact match; `linesize[0]=12032` (`%256==0`), `0/64` nonzero padding bytes before and after reuse. | No change needed. |
| H9 | `retain_on_error` safety | `NOT REPRODUCED` | `probe_after_fix.log`: injected DtoH failure (`719`) sets `retain_on_error=1`, post-error decode falls back to SW, held frame unref does not free (`free_delta=0`), close completes with `free_errors=0`. | No change needed. |
| H10 | `compute-sanitizer` validation | `NEED-INFO` | `compute-sanitizer.exe` is not installed in this environment. | Install CUDA Toolkit to run `agent/sanitize.ps1 -Mode Sanitizer -Tool All`. |

## H6: 10-Run T58 Statistical Table (`3.1.2` vs `3.1.5`, RTX 4070 SUPER)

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

## Additional Notes

- `nvjpeg2k_copy_plane_nt`: `test_t23_simd_pack` passed after the `v3.1.5` rebuild.
- `agent/make_release_zip.ps1`: `AVICAP32` is listed in a prefix-anchored regex without a trailing `\.dll$`; tightening it to `AVICAP32\.dll` is optional future cleanup.

## Limitations

- `compute-sanitizer.exe` (CUDA Toolkit) and Application Verifier were not installed in this environment, so H10 remains `NEED-INFO`.
- Driver version tested: NVIDIA `621.47` on GeForce RTX 4070 SUPER (Windows x64). Older drivers may return `CUDA_ERROR_PRIMARY_CTX_ACTIVE` on `cuDevicePrimaryCtxSetFlags_v2`; `v3.1.5` now logs that case at `AV_LOG_VERBOSE`.
