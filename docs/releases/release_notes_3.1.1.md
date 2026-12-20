## v3.1.1 — Reproducible Sources and Release Checks

### Bug Fixes

#### FFmpeg patch chain

- Synchronize the AC-4 and AV2 integration patches with the committed FFmpeg source tree used by the player. Remove overlapping changes from the AV2 patch so the patches can be applied in their intended order.
- Keep the JPEG 2000 decoder behavior introduced in v3.1.0, including the full-range sample, JP2 aspect-ratio and raw RGB color fixes.

### Improvements

#### Release verification

- Add release checks for uncommitted changes and source consistency across the FFmpeg, mpv and release repositories before publication.
- Check the release ZIP against the current player, FFmpeg binaries and reviewed Lua script before upload. Reject missing or mismatched files, conflicting player settings and duplicate or unexpected archive entries.
- Bind every release binary to the clean FFmpeg/mpv source commits with SHA-256 provenance, reject hidden Git working-tree edits, and require the complete FFmpeg patch chain to reproduce the checked-out source.

#### Color compatibility

- For a known raw three-component YCbCr JPEG 2000 stream without JP2 color metadata, use `-jp2_yuv_hint container` in FFmpeg or `--vd-lavc-o=jp2_yuv_hint=container` in mpv when the container supplies a recognized YUV matrix. In `auto`, full-resolution ambiguous three-component streams default to RGB.

### Patches Updated

- `patches/ffmpeg-9.0.2-ac4.patch` — synchronize the patch with the committed AC-4 decoder source.
- `patches/ffmpeg-9.0.2-libdav2d.patch` — synchronize the AV2 integration with the ordered FFmpeg patch chain.

### Verification

- Full release regression: 57 passed, 0 failed, 0 skipped, including T67's four-patch reconstruction and T68's source, provenance and payload guard tests.
- JPEG 2000 sample verification: 29 passed, 0 failed; four NLT samples emitted expected warnings.
- Release preflight: 35/35 checks passed. The archive contains 69 files in 6 folders, passed 7-Zip integrity validation, and was compared against current build outputs and portable runtime before publication.
- Compute Sanitizer was not available; parser mutation checks therefore do not establish sanitizer-backed memory safety.

### Component Versions

- **mpv**: v0.42.0-dev-g358bba389.
- **FFmpeg**: n9.0.2-8-g6884ad85 / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **libplacebo**: v7.387.0.
