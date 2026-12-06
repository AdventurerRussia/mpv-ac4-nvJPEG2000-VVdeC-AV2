# DCP XYZ12LE Colorimetry Audit

Date: 2026-12-06

## Verdict

The reported problem was partially confirmed. The main `jpeg2000_nvjpeg` GPU/system-memory path already assigned the correct DCP metadata, but early software fallback paths did not propagate it to the output frame.

FFmpeg represents the SMPTE ST 428-1 XYZ/YZX matrix as `AVCOL_SPC_RGB`; there is no separate `AVCOL_SPC_XYZ` enum in this FFmpeg version. `AVCOL_PRI_SMPTE428` and `AVCOL_TRC_SMPTE428` are aliases for the `SMPTEST428_1` names.

## Reproduction

A deterministic 16×16, 12-bit, three-component codestream with the DCI 2K profile (`Rsiz=3`) was used. A second copy changed the SIZ image origin to force the decoder's non-zero-offset software fallback.

Before the fix, the fallback output was:

```text
pix_fmt=xyz12le
color_range=pc
color_space=gbr
color_primaries=unknown
color_transfer=unknown
```

The primary GPU/system-memory path already reported `smpte428` for both primaries and transfer.

## Fix

- Detect DCI XYZ12LE from the codestream SIZ hints before early fallback branches.
- Set `AVCodecContext` DCP metadata before creating or using the software decoder.
- Synchronize profile and color metadata into the fallback `AVCodecContext` for every packet, including decoder signature changes.
- Keep the existing GPU frame metadata assignment, now sharing the same DCP metadata helper.

## Verification

After the fix, both paths report:

```text
pix_fmt=xyz12le
color_range=pc
color_space=gbr
color_primaries=smpte428
color_transfer=smpte428
```

- `test_t24_xyz12_colorimetry.c`: normal system-memory path and forced software fallback path passed; the existing T14 integration test covers the actual CUDA-frame path.
- Full regression: `21 PASS, 0 FAILED` (19 C tests, T14 zero-copy, T15 differential/resilience).
- Existing sample suite: `29 PASS, 0 FAILED`.
