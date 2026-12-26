## v3.2.1 — VVdeC decoder update and decoder hardening

### Improvements

- Updated the bundled Fraunhofer HHI VVdeC decoder from commit `00607ca1` to upstream commit `87e001ab` (`3.4.0-dev`).
- Included upstream fixes for allocation failures, decoder cleanup, task queue recovery, concurrent decoder logging, picture pool reuse, stale picture headers, subpicture layout, and nested scalable nesting SEI handling.
- Included upstream film-grain fixes that derive the grain seed from each picture's coded data and correct Cr intensity intervals.
- Included the upstream i386 without SSE2 build fix and runtime SIMD capability check.
- Kept the existing FFmpeg `libvvdec` integration and mpv decoder-priority patch unchanged; the public VVdeC C API remains compatible with the project integration.

### Verification

- Rebuilt VVdeC, FFmpeg and mpv from the pinned project sources.
- Confirmed `libvvdec.dll` is identical in the build install and portable player directories.
- Confirmed mpv selects `libvvdec` for the VVC codec-matrix fixture and decodes 12 frames successfully.
- Full default regression suite: `63 PASSED, 0 FAILED, 0 SKIPPED`.
- JPEG 2000 sample verification: `29 PASSED, 0 FAILED` (25 without errors and 4 with expected NLT warnings).
- Runtime import audit, source guard, build provenance check and archive payload check: `PASS`.

### Component Versions

- **mpv**: v0.42.0-dev-gfc265aa34.
- **FFmpeg**: n9.0.2-15-gf9fb208a / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`87e001a`).
- **libdav2d**: 0.0.1 (API 1.0.0; refreshed from the current dav2d archive).
- **yt-dlp**: 2026.12.12.
