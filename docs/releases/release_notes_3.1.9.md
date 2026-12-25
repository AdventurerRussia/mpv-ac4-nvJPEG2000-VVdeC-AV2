## v3.1.9 — Fix AV2 MP4 Playback Timing

### Improvements

#### `libdav2d` AV2 Decoder

- Corrected frame durations when one AV2 packet contains multiple display frames.
- Fixed MP4 streams whose packet durations were copied to every decoded frame, causing `test_av2_10s.mp4` to play at about 16 FPS instead of 30 FPS.
- Restored 30 FPS PTS progression for MP4 while preserving the existing MKV and IVF timing paths.
- Kept rounded packet durations used by VFR-like streams intact unless a packet duration is an exact multiple of the observed frame duration.

#### FFmpeg and mpv AV2 Timing

- FFmpeg now exposes the AV2 decoded picture rate through `avg_frame_rate` after stream analysis.
- mpv uses AV2 `r_frame_rate` during stream setup so the portable player reports the correct container rate before playback starts.
- Updated the published FFmpeg and mpv patch chain and the release mirror snapshots.

### AV2 Verification

- `test_av2_10s.mp4`: 300 decoded frames, `00:00:10.00`, 30 FPS.
- `test_av2_10s.mkv`: 300 decoded frames, `00:00:10.00`, 30 FPS.
- `test_av2_10s.ivf`: 300 decoded frames, `00:00:10.00`.
- Portable mpv reports `30 fps` and `container=30` for both MP4 and MKV.

### Performance

The table reports median FFmpeg `libdav2d` throughput from three runs after one warm-up run. Each run decodes 600 frames; these values measure decoder throughput and do not change the media playback rate. The GPU is not used by this software-decoding benchmark.

| Input | v3.1.8 | v3.1.9 | Change |
|---|---:|---:|---:|
| `test_av2_10s.mp4` | 4,918 FPS | 4,878 FPS | -0.81% |
| `test_av2_10s.mkv` | 4,918 FPS | 4,839 FPS | -1.61% |
| `test_av2_10s.ivf` | 5,000 FPS | 5,769 FPS | +15.38% |

### Component Versions

- **mpv**: v0.42.0-dev-ga68415448.
- **FFmpeg**: n9.0.2-15-gf9fb208a / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`00607ca`).
- **libdav2d**: 0.0.1 (API 1.0.0; refreshed from the current dav2d archive).
- **yt-dlp**: 2026.12.12.

