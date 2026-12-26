## v3.2.4 — automatic ProRes Vulkan Video playback with GPU hardware acceleration

### Improvements

- Added automatic local ProRes detection to the reviewed portable Lua script.
- Before decoder initialization, ProRes files now select `hwdec=vulkan`,
  `gpu-api=vulkan` and `gpu-context=winvk`, allowing mpv to use the Vulkan
  Video ProRes decoder without a separate launcher or per-file profile.
- Restored the configured D3D11 options when ProRes playback ends or the next
  file starts. User changes made while a ProRes file is playing are preserved.
- Added the `prores_vulkan` script option. Set
  `prores_vulkan=no` in `script-opts/jpeg2000-autotune.conf` to disable the
  automatic switch.
- Updated the portable packaging comments, README and project guide to cover
  the ProRes selector and its bundled `ffprobe.exe` requirement.
- JPEG 2000 thread probing now runs in the background. Closing mpv cancels the
  active ffprobe/ffmpeg job immediately and leaves the cache JSON unchanged for
  an incomplete profile.
- The player now confirms the `pause` property through mpv's boolean API and
  yields one event-loop tick before launching the first thread measurement, so
  playback cannot race the external probe. The user's pause state is restored
  after the measurements.

### Verification

- Focused LuaJIT autotuner regression: passed.
- ProRes → H.264 → ProRes in one mpv process: 3/3 files completed
  successfully. ProRes used `prores-vulkan`; H.264 used `h264-nvdec`.
- H.264 → ProRes → H.264 in one mpv process: 3/3 files completed
  successfully.
- Repeated ProRes → H.264 transitions across six files: 6/6 files completed
  successfully, with three Vulkan selections, three D3D11 restores and no
  renderer or decoder initialization failures.
- The 4K ProRes 4444 XQ stress fixture was 180 seconds at 3840×2160 and
  460.99 Mb/s. During a 120 second Vulkan Video playback sample on an RTX 4070
  SUPER, average GPU utilization was 31.23%, peak utilization was 90%, average
  board power was 21.94 W and peak VRAM usage was 2010 MiB.
- Playback pauses while the first background probe measures decoder thread
  counts. Closing mpv during that probe was verified to exit in about 1.12
  seconds while ffmpeg was still active; no incomplete cache profile was
  written.
- The complete default regression suite, sample verification, runtime import
  audit, release source guard and release payload checks are run by the
  release preparation command before publication.

### Component Versions

- **mpv**: v0.42.0-dev-g1df7813ca.
- **FFmpeg**: n9.0.2-15-gf9fb208a / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`87e001a`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.

### Build Artifact

The final portable archive is `MPV-AC4-nvJPEG2000-Windows-3.2.4-x64.zip`.

- Archive SHA-256: `285A583E073B238076A08280A8AF2E429C65F05FA55BA983FDBB31C9812B95C0`
- Archive size: `80,672,194` bytes
- Portable `mpv.exe` SHA-256: `EE9794935A13E6D38F3AA8C917A3DB7F28629357D9BCC71127BA94E07BEE31DB`
