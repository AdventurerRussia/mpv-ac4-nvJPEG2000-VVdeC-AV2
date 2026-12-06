## v1.9.7 — DCP XYZ12LE Colorimetry Fix

### Bug Fixes

#### DCP XYZ12LE metadata on software fallback

- Preserved SMPTE ST 428-1 metadata for `XYZ12LE` frames when a DCP stream enters the software fallback path.
- Applied DCP profile, primaries, transfer, `gbr`/XYZ colorspace, and full-range metadata before early fallback exits.
- Synchronized color metadata when the software fallback decoder is reused for a different stream signature.
- Added `tests/test_t24_xyz12_colorimetry.c` covering normal system-memory decode and a forced software fallback.

FFmpeg represents the SMPTE ST 428-1 XYZ/YZX matrix as `AVCOL_SPC_RGB`; this is the expected `gbr` colorspace value for the format.

### Improvements

#### Release archive compression

- Release ZIPs now use standard ZIP/Deflate compression with 7-Zip maximum settings: `-mx=9 -mfb=258 -mpass=15`.
- Optional ECT and AdvanceCOMP post-optimizers are tested when installed; the smallest valid archive is selected after `7z t` integrity and structure checks.
- The archive remains compatible with Windows Explorer and standard ZIP tools; no LZMA, Deflate64, Zstandard, or executable repacking is used.

### Verification

- Full regression: `21 PASS, 0 FAILED`.
- Sample suite: `29 PASS` (`25` GPU, `4` software-fallback checks).
- T24: both normal `XYZ12LE` output and forced software fallback report SMPTE 428-1 metadata.
- Release archive: standard Deflate ZIP, validated with `7z t`, no `.lua`, debug symbols, repository metadata, temporary files, or nested archives.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — preserves DCP `XYZ12LE` colorimetry through software fallback.

### Component Versions

- **mpv**: `v0.42.0-dev`
- **FFmpeg**: `n9.0.2`
- **nvJPEG2000**: `0.12.0.58`
- **VVdeC**: `3.4.0-dev`
- **libdav2d**: bundled AV2 decoder integration
