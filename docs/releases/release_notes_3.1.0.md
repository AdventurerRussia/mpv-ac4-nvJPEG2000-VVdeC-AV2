## v3.1.0 — JPEG 2000 Color and Aspect Ratio Fixes

### Bug Fixes

#### JPEG 2000 sample precision

- Expand full-range grayscale and RGB samples to the full output bit depth with rounding, preserving black and white for source precisions below the selected output format. Apply the same expansion to alpha components.
- Correct supported unsigned grayscale, gray/alpha and RGB software fallback output for the same precision conversions. Limited-range grayscale/RGB and YUV color components retain their existing code-value alignment.

#### JP2 sample aspect ratio

- Preserve representable sample aspect ratios when JP2 resolution boxes use large or negative decimal exponents. The decoder reduces the ratio before applying powers of ten and checks for overflow.

#### Raw JPEG 2000 color interpretation

- For full-resolution three-component codestreams without explicit JP2 color metadata, `jp2_yuv_hint=auto` now defaults to RGB, matching FFmpeg's native decoder. Explicit JP2 sRGB/sYCC metadata and Cinema XYZ classification retain priority; the four-component `auto` heuristic is unchanged.
- **Compatibility:** raw three-component YCbCr streams without JP2 color metadata are inherently ambiguous. When a known YCbCr stream has a recognized container YUV matrix, select `-jp2_yuv_hint container` in FFmpeg or `--vd-lavc-o=jp2_yuv_hint=container` in mpv. The previous default could interpret such streams as YUV from that matrix automatically.

### Verification

- Full regression suite: 55 passed, 0 failed, 0 skipped. The suite includes T62–T66, the 107-case T48 CUDA format matrix, and T60's 200,000 deterministic parser mutations. T60 ran without a memory-error detector.
- JPEG 2000 sample verification: 29 passed, 0 failed; four NLT samples emitted expected warnings. This checks decode completion rather than pixel accuracy for every sample.
- Full-range grayscale was checked at source depths 1–16 on system-memory, CUDA and software fallback paths, with limited-range controls. RGB, gray/alpha and YUVA samples were checked against independently decoded OpenJPEG component data; supported packed RGB/alpha software fallback was also checked.
- JP2 resolution metadata was checked on system-memory and CUDA frames. A known YCbCr stream was also checked with the explicit container hint through mpv's CUDA/D3D11 presentation path.
- Compute Sanitizer was not run; parser mutation results do not establish sanitizer-backed memory safety.

### Improvements

- Build and package `mpv.exe` and `libmpv-2.dll` from the same current mpv source tree. Release preflight also checks the library's build freshness.
- Synchronize the regression test sources and their helper scripts into the source repository. The Windows toolchain, build trees, and media fixtures remain separate workspace dependencies.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — JPEG 2000 sample expansion, raw color interpretation and JP2 aspect-ratio fixes.

### Component Versions

- **mpv**: v0.42.0-dev-g358bba389.
- **FFmpeg**: n9.0.2-7-g84aeedd7 / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **libplacebo**: v7.387.0.
