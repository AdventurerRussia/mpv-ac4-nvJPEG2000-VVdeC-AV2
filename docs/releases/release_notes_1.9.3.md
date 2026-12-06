## v1.9.3 — NVAPI Power Policy and First-Launch Stability

### Changes

- Added the mpv-owned NVIDIA power-profile patch:
  `--nvapi-power=off|auto|max`, default `off`.
- In `auto` mode, JPEG 2000 selects Prefer Maximum Performance and other
  codecs select Adaptive.
- Added an executable-owned DRS profile and a one-shot
  `MPV_NVAPI_RESTARTED` restart guard.
- Fixed reuse of an existing NVAPI application registration, avoiding duplicate
  registration failures (`NVAPI -167`) and ensuring `auto` can apply mode `1`.
- Added an explicit console status message for the active NVIDIA power mode.
- Changed the FFmpeg decoder notice to a short, non-warning informational
  message: `Power profile: controlled by mpv`.
- Fixed JPEG 2000 → other-codec transitions by waiting for the previous mpv
  process to exit before applying the Adaptive profile in the replacement
  process.
- Fixed automatic restart after drag-and-drop so mpv reopens the currently
  dropped file instead of the original command-line file.
- Fixed AV2 frame timestamp normalization in `libdav2d`, removing missing-PTS
  and non-monotonic DTS warnings for streams with reordered or incomplete
  packet timestamps.
- Changed the FFmpeg nvJPEG2000 decoder default to `nvapi_pstate=-1`, so a
  standalone FFmpeg process does not implicitly modify the persistent NVIDIA
  profile.
- Added repeatable background and first-launch validation scripts.
- The portable archive's `mpv/mpv.conf` enables `nvapi-power=auto`; the
  compiled mpv default remains `off` for standalone or custom configurations.

### Validation

- Fresh random-folder J2K launch: exit code 0, final NVAPI profile `mode=1`.
- Fresh random-folder H.264 transition: exit code 0, final profile `mode=0`.
- Fresh real `gpu-next`/D3D11 launch: 10 seconds, display drops `0`, decoder
  drops `0`, exit code 0.
- T01–T08, T12 and T13 decoder tests passed.
- T14 CUDA zero-copy smoke passed: 12 frames, GBRP12LE, 0 decode errors.

### Component versions

- **mpv**: `v0.42.0-dev-gd62a98e24-dirty`, built 2026-12-06
- **FFmpeg**: `n9.0.2-4-g1313d74`, libavcodec `63.1.102`
- **nvJPEG2000**: `0.12.0.58`
- **GPU used for validation**: NVIDIA GeForce RTX 4070 SUPER
- **NVIDIA driver**: `621.47`

### Power-mode transition verification

- RTX 4070 SUPER telemetry during JPEG 2000 → H.264: `2895 MHz / P0` while
  JPEG 2000 was active, then `210 MHz / P8` after the controlled restart.
- Final DRS query: Adaptive (`mode=0`).

The zero-copy result is specific to the tested CUDA path and hardware; it is
not a universal performance guarantee for every driver, monitor or stream.
