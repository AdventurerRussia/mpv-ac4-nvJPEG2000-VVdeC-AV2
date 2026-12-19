# JPEG 2000 Decoder Audit Follow-up, 2.9.0

Generated: 2026-12-19

## Scope and build state

This report records the follow-up audit of the `jpeg2000_nvjpeg` decoder in the FFmpeg 9.0.2 based 2.9.0 candidate. No release version was changed. No commit or push was made. Decoder source changes were synchronized into `patches/ffmpeg-9.0.2-nvjpeg2k.patch` and the local release mirror source snapshots.

The audit run completed against `R:\src\ffmpeg-upstream`. The ordinary installed FFmpeg DLL is `R:\install\bin\avcodec-63.dll`. The portable player DLL at `R:\MPV PLAYER AC-4\avcodec-63.dll` is older than the installed DLL and was not replaced as part of this audit. Treat the portable player folder as an older build until it is rebuilt or explicitly synchronized.

## Findings

| Item | Verdict | Result |
|---|---|---|
| R1 | NOT REPRODUCED | T40 JP2 enumerated color metadata regression passed. |
| R2 | NOT REPRODUCED | T59 matches the nvJPEG2000 0.12 SDK enum, ABI layout, and signatures. |
| R3 | FIXED, with explicit ambiguity | The hint matrix was run for 12 fixture/option combinations. Eight passed on both output paths. Four BT.709 tagged `auto`/`container` cases select YUV and differ from the native decoder's RGB output; `rgb` gives exact sample parity. |
| R4 | FIXED | Injected status 9 falls back for the affected frame and CUDA resumes. A hidden mpv seek check also confirmed CUDA before/after the backward seek. |
| R5 | FIXED | Five injected CUDA frame allocation failures produce 120/120 output frames through system memory; flush restores CUDA. The earlier red run produced 5/10 frames. |
| R6 | NEED-INFO | Four 500-frame routes had zero allocator callback thread mismatches. Compute Sanitizer is not installed, so memory/race checks remain unverified. |
| R7 | FIXED | Fallback settings are copied. Native and nvJPEG decoders produced the same normalized RGB output, exit code, and frame count for `explode` and `ignore_err`. The fixture remained decodable in both modes. |
| R8 | FIXED | T18 hardware frame pool sizing check passed. |
| R9 | FIXED | Injected first CUDA context entry failure in close retried destruction and ended with all tracked resource counts at zero. |
| R10 | FIXED | Loader enum includes status 10. Injected status 10 from StreamParse and Decode used software fallback; unknown status 11 also logged its number and fell back. SDK documentation describes status 10 for encoding, not decoding. |
| N1 | SKIPPED | No trusted non-type-3 Part-2 NLT reference stream is available. |

## Evidence and commands

### R1 and R2

Commands:

```powershell
powershell -ExecutionPolicy Bypass -File R:\agent\run_all_tests.ps1 -Only T40
powershell -ExecutionPolicy Bypass -File R:\agent\run_all_tests.ps1 -Only T59
```

T40 and T59 each exited 0 with `1 PASSED, 0 FAILED, 0 SKIPPED`. T59 reported that 5 enum groups, 6 x64 struct layouts, and 14 function signatures match SDK 0.12. Evidence: `tests/results/audit/20261219T124427Z/R1-T40.log` and `R2-T59.log`.

### R3: raw three-component color hint matrix

The active policy is implemented in `src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c`, in `classify_color()` and `container_is_yuv()`:

1. Three-component 12-bit Cinema XYZ is classified as XYZ.
2. Explicit JP2 sRGB and sYCC metadata select RGB and YUV respectively.
3. For streams without JP2 color metadata, `rgb` forces RGB.
4. `container` selects YUV when the container supplies a recognized YUV matrix.
5. Otherwise MCT selects RGB; with no MCT, a recognized container YUV matrix selects YUV; absent either signal, the default is RGB.

The 12 generated reports cover RGB and YCbCr MCT=0 fixtures, each tagged with BT.709 or untagged, under `auto`, `container`, and `rgb`. Both system-memory and CUDA output paths were compared with the native decoder. Summary: `tests/results/j2k_compare/R3-matrix-20261219/summary.md` and `summary.json`.

| Fixture | Hint | Native | System memory | CUDA software format | Comparison |
|---|---|---|---|---|---|
| RGB, untagged | auto | rgb24 | gbrp | gbrp | PASS |
| RGB, untagged | container | rgb24 | gbrp | gbrp | PASS |
| RGB, untagged | rgb | rgb24 | gbrp | gbrp | PASS |
| RGB, BT.709 | auto | rgb24 | yuv444p | yuv444p | FAIL |
| RGB, BT.709 | container | rgb24 | yuv444p | yuv444p | FAIL |
| RGB, BT.709 | rgb | rgb24 | gbrp | gbrp | PASS |
| YCbCr, untagged | auto | rgb24 | gbrp | gbrp | PASS |
| YCbCr, untagged | container | rgb24 | gbrp | gbrp | PASS |
| YCbCr, untagged | rgb | rgb24 | gbrp | gbrp | PASS |
| YCbCr, BT.709 | auto | rgb24 | yuv444p | yuv444p | FAIL |
| YCbCr, BT.709 | container | rgb24 | yuv444p | yuv444p | FAIL |
| YCbCr, BT.709 | rgb | rgb24 | gbrp | gbrp | PASS |

The four mismatches show that a BT.709 container tag can conflict with the actual raw component interpretation, which is not encoded by MCT=0 alone. The explicit `rgb` hint resolves those fixtures. The result is based on normalized sample comparisons; `framemd5` hashes are expected to differ when pixel formats differ. The four existing `sample_colr_*.jp2` controls passed on system-memory and CUDA paths: sRGB and both ICC fixtures selected GBRP, sYCC selected YUV444P. T40 also passed. Control reports are under `tests/results/audit/R3-controls-20261219T124232Z/`.

### R4 and R5

Command:

```powershell
powershell -ExecutionPolicy Bypass -File R:\agent\run_all_tests.ps1 -Only T61
```

The latest T61 run decoded 120/120 frames with exit code 0 for status 9 and CUDA allocation failure scenarios. R5 recorded 3 DtoH calls and 1 CPU pack call during system-memory fallback; the CUDA baseline recorded 120/120 CUDA frames and zero decoder DtoH/pack calls. Five allocation injections were followed by fallback, and flush recovery restored CUDA. The earlier red allocation-injection run output only 5/10 frames. Evidence: `tests/results/fault_injection/T61-20261219-144436/report.md` and `report.json`; the earlier red run is `tests/results/fault_injection/T61-20261219-123845/report.json`.

The hidden mpv check injected status 9, sought backward from 0.375 s to 0.25 s, and confirmed the GPU path after both the fault and seek. mpv exited 0. Evidence: `tests/results/audit/R4-mpv-seek-20261219T121956Z/report.json` and `mpv.log`.

### R6: allocator callback threads

Each route decoded 500 frames with zero callback thread ID mismatches:

| Output path | Threads | Result |
|---|---:|---|
| System memory | 1 | PASS, 42 allocator events, 0 mismatches |
| System memory | 4 | PASS, 98 allocator events, 0 mismatches |
| CUDA | 1 | PASS, 42 allocator events, 0 mismatches |
| CUDA | 4 | PASS, 103 allocator events, 0 mismatches |

The runner searched `CUDA_PATH`, `C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\*\bin`, and `PATH`; no `compute-sanitizer.exe` was found. `agent/sanitize.ps1 -Mode Sanitizer -Tool All` therefore exited 2. Memcheck, racecheck, synccheck, and initcheck were not run. Evidence is in `tests/results/audit/20261219T124427Z/R6-*/report.json` and `R6-compute-sanitizer.log`.

### R7: error handling and corrupt-frame behavior

The source contract check confirmed that `sw_fallback()` copies `flags`, `flags2`, `err_recognition`, `skip_frame`, and color metadata. The separate corrupted-stream comparison used `tests/results/audit/R7-corrupt-20261219/report.json`: native and nvJPEG decoding both exited 0 and output 3/3 frames for both `explode` and `ignore_err`. Normalized RGB frame hashes match across decoders for each mode. The fixture remained decodable, so this run does not show that `explode` detected a corrupt frame. T15 also passed its 20 differential and truncation checks in the complete run.

### R8, R9, and R10

T18 exited 0 with `1 PASSED, 0 FAILED, 0 SKIPPED`; evidence: `tests/results/audit/20261219T124427Z/R8-T18.log`.

For R9, T61 injected a first `cuda_enter()` failure during close. The decoder retried destruction. Its cleanup log reported `dev_bufs=0 host_bufs=0 dev_cache=0 pinned_cache=0 cuda_stream=0 jpeg_stream=0 decode_state=0 handle=0`. Evidence: the `cuda_enter_close` logs and JSON in `tests/results/fault_injection/T61-20261219-144436/`.

The SDK status table from the installed SDK 0.12 header and documentation is:

| Status | Value | SDK meaning | Decoder treatment |
|---|---:|---|---|
| `SUCCESS` | 0 | Success | Continue decoding. |
| `NOT_INITIALIZED` | 1 | Library/API not initialized | Known API failure: return an error from parse/decode (metadata failures use invalid data). |
| `INVALID_PARAMETER` | 2 | Invalid argument | Known API failure: return an error. |
| `BAD_JPEG` | 3 | Invalid JPEG 2000 data | Frame-level software fallback; do not make fallback sticky. |
| `JPEG_NOT_SUPPORTED` | 4 | Stream feature not supported | On StreamParse/image-info errors, software fallback is sticky. On Decode errors, fallback applies to the current frame and CUDA can be retried on the next frame. |
| `ALLOCATOR_FAILURE` | 5 | Allocator failure | Known API failure: return an error. |
| `EXECUTION_FAILED` | 6 | Device execution failed | Known API failure: return an error. |
| `ARCH_MISMATCH` | 7 | Device architecture is unsupported | On StreamParse/image-info errors, software fallback is sticky. On Decode errors, fallback applies to the current frame and CUDA can be retried on the next frame. |
| `INTERNAL_ERROR` | 8 | Internal library failure | Known API failure: return an error. |
| `IMPLEMENTATION_NOT_SUPPORTED` | 9 | API/operation not supported by backend | StreamParse/image-info failure uses sticky software fallback. A Decode failure falls back for the affected frame and CUDA is retried on the next frame. |
| `TILE_TOO_LARGE` | 10 | Tile-part length exceeds the four-byte Psot limit | Treated as unsupported and routed to software fallback. Parse/image-info failure is sticky; a Decode failure is frame-level. The SDK release notes specifically document it as returned by `nvjpeg2kEncode`; no real decoder return was reproduced. |

T59 verifies the loader enum against the SDK. Status 11 was injected separately after StreamParse and Decode; both paths logged `unknown nvjpeg2k status (11)`, fell back to software, and output 120/120 frames. Red runs for status 10 and unknown status 11 dropped one frame; the final T61 run passed both status-10 cases and both unknown-status cases. Evidence: `tests/results/fault_injection/T61-20261219-144436/report.json`; earlier red examples are in `T61-20261219-123926/report.json` and `T61-20261219-134603/report.md`.

### N1 and parser harness

No trusted non-type-3 Part-2 NLT stream and reference decoder are available. N1 remains skipped.

The supplied parser/packing harness completed 14,552 CPU packing cases with zero mismatches and 1,000,000 parser fuzz iterations. Both ran without ASan, UBSan, PageHeap, or another memory detector. This is completion evidence only and does not establish memory safety. The regular T60 run completed 200,000 deterministic mutations and explicitly reported `memory-check mode: none`. Evidence: `tests/results/audit_harness/jpeg2000_audit_harness/harness_run.log` and `tests/results/parser_fuzz/20261219T125403Z.json`.

## Full regression

Command:

```powershell
powershell -ExecutionPolicy Bypass -File R:\agent\run_all_tests.ps1
powershell -ExecutionPolicy Bypass -File R:\agent\run_all_tests.ps1 -Only T54
powershell -ExecutionPolicy Bypass -File R:\agent\run_all_tests.ps1 -Only T57
```

Results:

| Run | Passed | Failed | Skipped | Exit |
|---|---:|---:|---:|---:|
| Default suite | 50 | 0 | 0 | 0 |
| T54 targeted | 1 | 0 | 0 | 0 |
| T57 targeted | 1 | 0 | 0 | 0 |

The default included 33 C/API tests and 17 integration, extended, and matrix suites. T48 passed all 107 format/precision combinations. T54 frame hashes matched for 1, 2, 4, 6, and 8 threads. T57 measured maximum concurrency of 1 for single-thread system-memory decoding and 4 for four-thread system-memory and CUDA paths. T60's 200,000 parser mutations passed without a memory detector; see the limitation above.

Logs: `tests/results/audit/full-regression-20261219T125341Z/run_all_tests.log`, `T54.log`, and `T57.log`.

## Source, patch, and binary checks

`agent/update_nvjpeg_patch.ps1` completed and regenerated `patches/ffmpeg-9.0.2-nvjpeg2k.patch`, `mpv-ac4-repo/patches/ffmpeg-9.0.2-nvjpeg2k.patch`, and the mirror snapshots `src/nvjpeg2kdec.c`, `src/nvjpeg2k_loader.h`, and `src/nvjpeg2k_pack.h` from the active FFmpeg source. The local release mirror was then synchronized with `agent/sync_release_repo.ps1 -Version 2.9.0`, without `-Commit` or `-Push`.

No `NVJ2K_FI`, `NVJ2K_FAIL`, or `NVJ2K_FAULT` marker is present in the regular decoder source, generated patch, or regular deployed DLLs. The separately built FI DLL remains under `tests/results/fault_injection/` and is not the regular player DLL. The installed DLL and portable player DLL have different hashes and timestamps; this audit did not rebuild the player executable or replace its DLL.

Changed source and tools for this follow-up:

- `src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c`
- `src/ffmpeg-upstream/libavcodec/nvjpeg2k_loader.h`
- `patches/ffmpeg-9.0.2-nvjpeg2k.patch`
- `agent/audit.ps1`
- `agent/run_all_tests.ps1`
- `docs/jpeg2000_decoder_audit_2.9.0_2026-12-19.md`
- `GEMINI.md`
- Synchronized release mirror copies of the decoder source, loader header, patch, and listed project documentation/tooling.

No release archive was created. No commit, push, or version change was made.
