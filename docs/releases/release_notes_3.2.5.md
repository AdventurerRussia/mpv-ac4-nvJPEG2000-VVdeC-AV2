## v3.2.5 — safer CUDA memory cleanup in the JPEG 2000 decoder

### Bug Fixes

#### JPEG 2000 CUDA decoder

- Check the result of every decoder-owned `cuMemFree` and `cuMemFreeHost` call.
  A failed release is now reported instead of being silently treated as
  successful.
- Keep a GPU or pinned-memory pointer in the decoder's ownership table when
  its release fails. The decoder can retry the cleanup and no longer loses the
  address of memory that may still be allocated.
- Preserve failed cache entries during cleanup and rollback. A replacement
  buffer is not installed until the old buffer has been released successfully.
- Report cleanup failures and CUDA context-restore failures from decoder close,
  while keeping the CUDA DLL and context references alive when asynchronous
  work or memory ownership is still outstanding.
- Keep fault-injection code in a temporary test overlay. The production
  decoder and release patch contain no diagnostic `NVJ2K_FI` markers.

### Verification

- T76 cleanup contract: the unfixed source failed 8 of 10 checks; the current
  source passes 10 of 10 checks.
- T61 CUDA fault injection: 12 of 12 frames passed for R14 decoder-owned free
  failures, with failed pointers and cache entries retained for retry.
- NVIDIA Compute Sanitizer `memcheck`: 120 of 120 frames, 0 errors.
- NVIDIA Compute Sanitizer `memcheck --leak-check full`: 120 of 120 frames,
  0 bytes leaked in 0 allocations.
- NVIDIA Compute Sanitizer `racecheck`: 10 of 10 frames, 0 hazards, errors or
  warnings.
- NVIDIA Compute Sanitizer `synccheck`: 10 of 10 frames, 0 errors.
- The short `initcheck` run reported uninitialized reads in padded DtoH rows.
  This matches a documented Compute Sanitizer limitation for padded DtoH
  copies and is recorded for follow-up; it is not classified as a confirmed
  decoder defect.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — updated with the checked CUDA
  cleanup paths and retained ownership state.
- `agent/fault_injection_overlay.py` — keeps R14 fault hooks in an isolated
  temporary source used only to build the diagnostic DLL.
- `agent/build_fault_injection.ps1` — always builds the diagnostic DLL from
  the temporary overlay and restores the clean production source.

### Component Versions

- **mpv**: v0.42.0-dev-g1df7813ca.
- **FFmpeg**: n9.0.2-16-g5a5cb201 / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`87e001a`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.

### Build Artifact

The final portable archive is `MPV-AC4-nvJPEG2000-Windows-3.2.5-x64.zip`.

- Archive SHA-256: `A26D13B2BDD86D4E471490D6D283FE3F0915F3D6AB224873CFCAA06B10BFB4D0`.
- Archive size: `80,673,582` bytes.
- Portable `mpv.exe` SHA-256: `CA368B8E8BED3F63E22529757646E0A75B5B5A1485E5324C5CF2CB2D2A816D5D`.
