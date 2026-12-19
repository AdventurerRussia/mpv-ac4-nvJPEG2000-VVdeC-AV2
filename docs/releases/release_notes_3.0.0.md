## v3.0.0 — JPEG 2000 Decoder Reliability and XYZ12 Playback

### New Features

#### JPEG 2000 color interpretation
- Add the `jp2_yuv_hint=auto|container|rgb` decoder option for raw three-component JPEG 2000 streams without JP2 color metadata. Explicit JP2 sRGB/sYCC metadata and Cinema XYZ detection retain priority.
- `auto` keeps the existing MCT/container heuristic, `container` prefers a recognized container YUV matrix for ambiguous streams, and `rgb` forces RGB interpretation.

#### Matroska AV2
- Map the Matroska `V_AV2` video track identifier to mpv's `av2` codec name so AV2 tracks can be selected by the player.

### Improvements & Bug Fixes

#### nvJPEG2000 fallback and recovery
- If CUDA frame allocation fails, output frames through system memory and keep frame-thread workers on that path until decoder flush. Flush allows CUDA allocation to be attempted again.
- Pass `err_recognition` and `skip_frame` to the native software decoder, alongside the existing FFmpeg decoder flags and color metadata.
- Treat `TILE_TOO_LARGE` and unknown nvJPEG2000 status values as software-fallback conditions. Unknown values are logged with their numeric status.
- Retry CUDA decoding on later frames after a frame-level unsupported `Decode()` status instead of making CUDA fallback permanent.
- Retry CUDA context entry during shutdown when the first attempt fails, allowing decoder resources to be released safely.

#### CUDA/D3D11 presentation
- Convert packed XYZ12 frames to RGBA64 on the CUDA device for D3D11 presentation, allowing the renderer to display XYZ12 content through a supported texture format.
- Improve CUDA/D3D11 resource mapping, synchronization, error handling, and cleanup.

#### Decoder option details
- Restrict `nvapi_pstate` to its supported values (`-1..1`).
- Clarify automatic CUDA frame-pool sizing when frame threading is active.

### Verification

- Full regression suite: 50 passed, 0 failed, 0 skipped. T48 passed all 107 format/precision combinations. Targeted T54 and T57 checks also passed.
- Player codec matrix (T30): JPEG 2000, VVC, and AV2 passed. AV2 in Matroska selected `libdav2d` and completed playback. FFmpeg identified the stream as AV2 and decoded a frame with `libdav2d`.
- JPEG 2000 sample verification: 29 passed, 0 failed; four NLT samples emitted expected warnings.
- CUDA fault-injection checks (T61): all nine scenarios produced 120/120 frames, including allocation failure, status fallback, flush recovery, and close cleanup.
- Injected status 10 and unknown status 11 both fell back successfully. The SDK documentation describes `TILE_TOO_LARGE` for encoding; a real decoder return was not reproduced.
- The 12-case color-hint matrix matched the native decoder in 8 cases. Four BT.709-tagged raw-stream cases with `auto` or `container` select YUV while the native decoder outputs RGB; forcing `rgb` matched those fixtures. This remains an ambiguity when container tags conflict with raw component interpretation.
- T60 completed 200,000 deterministic parser mutations, and the supplied harness completed 1,000,000 parser iterations without a memory detector. These runs do not establish sanitizer-backed memory safety. Compute Sanitizer was unavailable for the allocator-thread checks.
- No v2.9.0-to-v3.0.0 performance comparison was run, so no performance claims are included.
- The rebuilt `mpv.exe`, FFmpeg DLLs, and FFmpeg tools were synchronized to the portable player folder. SHA-256 checks matched the build outputs, and the runtime audit resolved imports for all 55 scanned PE files.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — decoder color hints, fallback and CUDA recovery changes.
- `patches/mpv-0.42.0-cuda-d3d11-interop.patch` — XYZ12 presentation, CUDA/D3D11 interop updates, and Matroska AV2 mapping.

### Component Versions

- **mpv**: v0.42.0-dev-g358bba389.
- **FFmpeg**: n9.0.2-7-g84aeedd7 / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **libplacebo**: v7.387.0.
