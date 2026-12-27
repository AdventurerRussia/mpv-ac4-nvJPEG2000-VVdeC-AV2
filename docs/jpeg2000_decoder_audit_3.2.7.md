# JPEG 2000 Decoder Audit, 3.2.7

Generated: 2026-12-27

Scope: `R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c`, its dynamic loader, CUDA resource cleanup, system-memory fallback, and the registered audit findings in `tests/audit/findings.json`.

The audit used the existing T40, T59, T61, T70 and T18 checks plus the new T82 reproducer. Production source was checked after every fault-injection build; no `NVJ2K_FI` or `NVJ2K_FAULT_INJECTION` marker remains in the regular decoder source.

## Findings

| ID | Severity | Verdict | Evidence | Summary |
|---|---|---|---|---|
| R1 | Medium | NOT REPRODUCED | T40 | JP2 color metadata enumeration passed. |
| R2 | Medium | NOT REPRODUCED | T59 | Loader enums, x64 layouts and function signatures match nvJPEG2000 SDK 0.12. |
| R3 | Low | FIXED | `j2k_compare` matrix | Explicit RGB hint resolves raw three-component streams whose container color tag conflicts with the component interpretation. |
| R4 | Low | FIXED | T61 `decode_status_9` | A transient Decode status 9 falls back for the affected frame and CUDA resumes. |
| R5 | Low | FIXED | T61 `hwbuf_alloc`, `flush_recovery` | CUDA frame allocation failures use system-memory fallback and flush restores CUDA. The pinned planar path reports `CPU pack calls=0`, which is expected for the current optimization. |
| R6 | Low | NEED-INFO | T61 thread-ID checks; Compute Sanitizer run | Allocator callback thread IDs had no mismatches in the available checks. The current Compute Sanitizer racecheck run stalled at frame 7 and was terminated; memory and race safety remain unverified. |
| R7 | Low | FIXED | T70/source contract | Software fallback copies decoder error handling, skip and color settings. |
| R8 | Low | FIXED | T18 | Decoder option and pool sizing regression passed. |
| R9 | Informational | FIXED | T61 `cuda_enter_close` | Close retries CUDA context entry and cleans tracked resources. |
| R10 | Medium | FIXED | T59/T61 | Status 10 and unknown status 11 use the software fallback policy. |
| R12 | Medium | FIXED | T61 and T82 | Allocator and CUDA destruction failures are logged and propagated through the decoder close callback as `AVERROR_EXTERNAL`; the public `avcodec_free_context` path still returns success because it does not expose decoder close status. |
| N1 | Optional | SKIPPED | No trusted reference stream | Non-type-3 Part-2 NLT output cannot be compared without a trusted stream and reference decoder. |

## R12: allocator destruction error is now returned by the decoder close callback

The reproducer injects allocator free failures with:

```text
NVJ2K_FI=free_status:0:100:1
```

The fixed decoder returns `AVERROR_EXTERNAL` from `nvjpeg2k_decode_close()` when the fault reaches `DecodeStateDestroy` or CUDA resource cleanup. On 120 requested frames the regression test verifies:

- 104 injected allocator free failures;
- allocator free fault markers and a cleanup error in the decoder log;
- 120 output frames;
- the `close_ret` assignment in the production source;
- FFmpeg process exit code `0`.

`nvjpeg2k_decode_close()` now records the first cleanup failure from `DecodeStateDestroy`, `StreamDestroy`, `nvjpeg2kDestroy`, CUDA event/stream destruction, and decoder owned buffer/cache release. It also retains CUDA DLL/resource ownership when cleanup fails. FFmpeg's context free helper intentionally ignores the codec close return, so T61/T82 validate the callback contract directly and document the expected process-level exit code.

T82 is an audit regression: it returns PASS when allocator cleanup is injected, all requested frames are produced, and the close callback records `AVERROR_EXTERNAL`.

## Tests added or updated

- `tests/test_t82_decoder_close_error.ps1` reproduces R12 and writes a JSON/Markdown report under `tests/results/jpeg2000_audit/`.
- `tests/test_t61_fault_injection.ps1` accepts `CPU pack calls=0` when the pinned planar path reports `pinned planar frames`, while still requiring system-memory transfer activity.
- `agent/audit.ps1` now captures child PowerShell and compiler stderr without interrupting the fault-injection builder before its source restore. Its per-item exit status is independent of unrelated T61 cases.
- `agent/fault_injection_overlay.py` was updated for the current pinned-frame pool comment so the temporary overlay has a stable anchor.

## Commands and results

```powershell
powershell -ExecutionPolicy Bypass -File R:\agent\run_all_tests.ps1 -Only T70
powershell -ExecutionPolicy Bypass -File R:\agent\run_all_tests.ps1 -Only T61
powershell -ExecutionPolicy Bypass -File R:\agent\run_all_tests.ps1 -Only T82
```

Results:

- T70: PASS;
- T61: all recovery and status cases PASS; R12 verifies the injected cleanup failure is recorded in `close_ret`;
- T82: PASS, fixed close contract verified (`DecodeStateDestroy failed (5)` with `close_ret` recorded and process exit 0);
- final source marker check: zero fault-injection markers in the regular decoder source.

The production decoder fix is present in `src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c`; no commit or push was made.
