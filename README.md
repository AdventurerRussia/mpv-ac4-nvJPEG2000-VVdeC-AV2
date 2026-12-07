# MPV-Andromeda — AC-4, NVIDIA nvJPEG2000, VVdeC & AV2 (Windows x64)

[![Build](https://img.shields.io/badge/build-2.3.0-blue?style=flat-square)](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases/tag/v2.3.0)
[![mpv](https://img.shields.io/badge/mpv-0.42.0--dev-orange?style=flat-square)](https://github.com/mpv-player/mpv)
[![FFmpeg](https://img.shields.io/badge/FFmpeg-9.0.2-red?style=flat-square)](https://github.com/FFmpeg/FFmpeg/tree/release/9.0)
[![VVdeC](https://img.shields.io/badge/VVdeC-3.4.0--dev-blue?style=flat-square)](https://github.com/fraunhoferhhi/vvdec)
[![nvJPEG2000](https://img.shields.io/badge/nvJPEG2000-0.12.0-76B900?style=flat-square&logo=nvidia&logoColor=white)](https://developer.nvidia.com/nvjpeg2000)
[![libplacebo](https://img.shields.io/badge/libplacebo-7.387.0-purple?style=flat-square)](https://github.com/haasn/libplacebo)
[![libass](https://img.shields.io/badge/libass-0.17.4-teal?style=flat-square)](https://github.com/libass/libass)
[![Dolby AC-4](https://img.shields.io/badge/audio-Dolby%20AC--4-success?style=flat-square)](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319001/01.03.01_60/ts_10319001v010301p.pdf)
[![NVIDIA nvJPEG2000](https://img.shields.io/badge/video-NVIDIA%20nvJPEG2000-76B900?style=flat-square&logo=nvidia&logoColor=white)](https://developer.nvidia.com/nvjpeg2000)
[![H.266 / VVC](https://img.shields.io/badge/video-H.266%20%2F%20VVC-2962FF?style=flat-square)](https://github.com/fraunhoferhhi/vvdec)
[![AV2 / dav2d](https://img.shields.io/badge/video-AV2%20%2F%20dav2d-FF6D00?style=flat-square)](https://code.videolan.org/videolan/dav2d)
[![Windows x64](https://img.shields.io/badge/platform-Windows%20x64-informational?style=flat-square)](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases)

A custom **Windows x64 build of [mpv](https://github.com/mpv-player/mpv)** that combines a patched FFmpeg multimedia pipeline with four optional/custom decoding capabilities:

- **Dolby AC-4 audio** — native decoding integrated into a custom FFmpeg build, including stereo and multichannel presentations.
- **JPEG 2000 video on NVIDIA GPUs** — an optional CUDA-based decoder powered by NVIDIA `nvJPEG2000`; it also has automatic software fallback. 12-bit Digital Cinema XYZ (`AV_PIX_FMT_XYZ12LE`) and supported RGB, YUV, grayscale and alpha layouts are available. Release 2.3.0 supports verified CUDA zero-copy output for 35 planar pixel formats. Tested YUV 4:4:0 streams require software fallback with nvJPEG2000 0.12.
- **H.266 / VVC video** — software decoding through Fraunhofer HHI VVdeC (`libvvdec`). An mpv priority patch makes VVdeC preferred over the FFmpeg native `vvc` decoder when no suitable hardware decoder is available; `vvc` remains available and can be forced with `--vd=vvc`.
- **AV2 video (`dav2d`)** — software decoding through VideoLAN `dav2d` (`libdav2d`), statically linked into FFmpeg with an AV2 parser and IVF, Matroska and MP4 container registration.

The build combines **mpv v0.42.0-dev** (the specific commit used by the package should be recorded in each release) with **FFmpeg n9.0.2** and the component versions listed below.

---

> **Experimental project**
>
> This is an experimental, AI-assisted project created primarily for learning and exploration. Implementation and test cases were developed with AI assistance and based on relevant upstream documentation and source code.
>
> The project is provided as-is, without guarantees of reliability, completeness or compatibility. It is not intended to be a production-ready alternative to upstream mpv or FFmpeg.

---

## About The Project

This project extends mpv's playback support for formats that are not available in a typical Windows mpv/FFmpeg build.

### Dolby AC-4 in FFmpeg

The upstream FFmpeg codebase provides AC-4 stream demuxing but does not include this build's AC-4 audio decoder. The decoder is based on the implementation from [Paul B Mahol (richardpl)](https://github.com/richardpl) in [librempeg](https://github.com/librempeg/librempeg), adapted for the FFmpeg 9.0 `FFCodec` and `FFCodecParser` APIs. This repository also retains a patch for FFmpeg 7.1; the current Windows package is built with FFmpeg 9.0.2.

### NVIDIA nvJPEG2000

The optional `jpeg2000_nvjpeg` decoder uses NVIDIA nvJPEG2000 and the CUDA driver API to decode supported JPEG 2000 streams on the GPU. The Windows portable profile selects it first with `--vd=jpeg2000_nvjpeg`; mpv then keeps the regular FFmpeg `jpeg2000` decoder as a fallback on AMD or when CUDA is unavailable. For video hardware acceleration the profile uses `--gpu-api=d3d11 --hwdec=nvdec,d3d11va`: NVIDIA tries CUDA/NVDEC first, while AMD falls through to D3D11VA without a launcher.

The native mpv CUDA–D3D11 output path is provided by
`patches/mpv-0.42.0-cuda-d3d11-interop.patch`. It maps shared D3D11 textures
to CUDA arrays for `gpu-next`, preserving GPU residency on NVIDIA while
retaining the ordered D3D11VA fallback for non-NVIDIA adapters.

GPU support is intentionally conditional. Unknown subsampling, signed components, precisions outside 1–16, unsupported non-linear transforms and non-zero image/tile offsets fall back to the software decoder. Unsupported streams are handled using the fallback logic in `src/nvjpeg2kdec.c`; a single bad/corrupt packet is not assumed to permanently disable all GPU decoding.

#### CUDA zero-copy output (v2.3.0)

The verified GPU-resident output formats include:

- Planar RGB (GBRP), RGB with alpha (GBRAP), and grayscale at 8, 10, 12, and 16 bits.
- Planar YUV 4:2:0, 4:2:2, and 4:4:4 at 8, 10, 12, and 16 bits.
- Planar YUV with alpha (YUVA) at the same output depths, except YUVA 4:2:0 uses 8-, 10-, and 16-bit output containers. Sources with 11- or 12-bit YUVA 4:2:0 use the 16-bit container.

For intermediate sample precisions, a CUDA kernel aligns samples directly in GPU memory. Supported frames can pass from the decoder to the D3D11 renderer without a decoder-side GPU-to-CPU transfer or CPU packing step. Packed YA and XYZ continue to use their existing fallback paths. Tested 4:4:0 streams are rejected by nvJPEG2000 0.12 and fall back to software decoding. FFmpeg also lacks a standard 16-bit YUV 4:4:0 pixel format.

Release verification covered 90 format/precision combinations and six odd-sized CUDA–D3D11 playback cases. Six 4K GBRP frames matched the system-memory output byte for byte. On an RTX 4070 SUPER, the tested 4K GBRP stream decoded at approximately 16.8 FPS before and after the zero-copy change.

See the [v2.3.0 release notes](docs/releases/release_notes_2.3.0.md) for the full verification results.

### Fraunhofer VVdeC for H.266 / VVC

[VVdeC](https://github.com/fraunhoferhhi/vvdec) is integrated into FFmpeg as `libvvdec`. The accompanying mpv patch prefers `libvvdec` over the native `vvc` decoder when no suitable hardware decoder is available. The native decoder remains selectable with `--vd=vvc`.

### VideoLAN dav2d for AV2

[dav2d](https://code.videolan.org/videolan/dav2d) is integrated as `libdav2d`, statically linked into FFmpeg. It supports the formats and metadata implemented by this integration and registers an AV2 parser and common IVF, Matroska and MP4 container identifiers.

Component version numbers and upstream commits should be treated as build-specific values. Exact source versions used for a release are documented in that release's notes.

### Component Versions

| Component | Version | Role |
|---|---|---|
| [mpv](https://github.com/mpv-player/mpv) | `v0.42.0-dev` | Media player; exact commit is release-specific |
| [FFmpeg](https://github.com/FFmpeg/FFmpeg/tree/release/9.0) | `n9.0.2` ("Lei") | Patched decoding and media framework |
| [VVdeC](https://github.com/fraunhoferhhi/vvdec) | `3.4.0-dev` | H.266 / VVC software decoder |
| [dav2d](https://code.videolan.org/videolan/dav2d) | Build-specific upstream commit | AV2 software decoder; statically linked |
| [libplacebo](https://github.com/haasn/libplacebo) | `v7.387.0` | GPU rendering and video processing |
| [libass](https://github.com/libass/libass) | `0.17.4` | Subtitle rendering |
| [NVIDIA nvJPEG2000](https://developer.nvidia.com/nvjpeg2000) | `0.12.0` (`0.12.0.58`) | JPEG 2000 GPU decoder runtime (`nvjpeg2k_0.dll`) |
| [yt-dlp](https://github.com/yt-dlp/yt-dlp) | `2026.12.06` | Online media playback support |

FFmpeg library versions in this build: `libavcodec 63.1.102`, `libavformat 63.1.102`, `libavutil 61.1.102`, and `libswresample 7.1.102`.

---

## Download Prebuilt Release (Portable)

Ready-to-use portable packages for Windows x64 are available in the [Releases](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases) section.

The latest release is [MPV-Andromeda v2.3.0](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases/tag/v2.3.0). Download [MPV-AC4-nvJPEG2000-Windows-2.3.0-x64.zip](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases/download/v2.3.0/MPV-AC4-nvJPEG2000-Windows-2.3.0-x64.zip) (76.7 MiB).

### Representative Package Layout

```text
MPV-AC4-nvJPEG2000-Windows-x64/
├── installer/
│   ├── mpv-install.bat
│   └── mpv-uninstall.bat
├── fonts/
├── mpv/
├── script-opts/
├── scripts/
├── shaders/
├── mpv.com
├── mpv.exe
├── yt-dlp.exe
├── nvjpeg2k_0.dll
├── libvvdec.dll
└── *.dll
```

`script-opts/`, `scripts/`, `fonts/`, and `shaders/` are user-customizable directories. The exact contents of a release archive should be verified in its Assets list rather than inferred from this representative layout.

---

## Technical Details

### Dolby AC-4

- `libavcodec/kbdwin.h` increases `FF_KBD_WINDOW_MAX` from 1024 to 2048 points for the 2048-point AC-4 Kaiser-Bessel window.
- `libavcodec/ac4dec.c` implements an internal scalar FFT helper required by this port without depending on private, unexported FFmpeg DSP symbols.
- `libavcodec/ac4_parser.c` uses the FFmpeg 9.0 internal parser API.
- `ff_ac4_decoder` and `ff_ac4_parser` are registered by the codec/parser registration paths and the FFmpeg Makefiles.

### NVIDIA nvJPEG2000

- Optional decoder: `jpeg2000_nvjpeg`.
- `nvjpeg2k_0.dll` is loaded from the application/module directory or System32 using the Windows loader search flags implemented in `nvjpeg2kdec.c`; `nvcuda.dll` is loaded from System32.
- No CUDA toolkit is needed at build time. nvJPEG2000 is a runtime dependency.
- The nvJPEG2000 library version is checked using `nvjpeg2kGetProperty`; runtime initialization requires nvJPEG2000 0.8 or newer.
- Device memory uses CUDA pitched allocation or falls back to ordinary CUDA allocation. Supported CUDA hardware frames are decoded directly into GPU memory. Pinned host staging is used when system-memory output is required.
- CUDA context switching is tracked and prior contexts are restored only where the decoder changed them.
- Supported output formats are limited to the formats declared in `nvjpeg2k_pix_fmts` and by stream/component characteristics.
- Dynamic stream transitions require a new FFmpeg frame allocation and downstream reconfiguration; this is supported for changing supported dimensions, formats and component layouts, subject to the fallback rules above.

The NVAPI power-management integration is an optional Windows/NVIDIA-specific feature:

- `-nvapi_pstate 1` requests Prefer Maximum Performance (explicit opt-in).
- `-nvapi_pstate 0` requests Adaptive/Normal mode.
- `-nvapi_pstate -1` disables NVAPI power-mode control.
- `-nvapi_restore 0` keeps a changed setting on decoder close (default).
- `-nvapi_restore 1` attempts to restore the previous setting on close.

The default is now `-nvapi_pstate -1`: the FFmpeg decoder does not modify the
persistent NVIDIA driver profile implicitly. Player-level policy and restart
handling must explicitly opt in to power-profile changes.

NVAPI behavior depends on driver support and privileges. Status messages may report that a setting was written but not verified for the current executable/profile.

The companion mpv integration is provided by `patches/mpv-0.42.0-nvapi-power-profile.patch`.
It adds `--nvapi-power=off|auto|max` (default `off`). In `auto` mode, JPEG 2000
selects Prefer Maximum Performance and other codecs select Adaptive. The player
uses an executable-owned profile and a one-shot `MPV_NVAPI_RESTARTED` guard when
the profile must be activated by restarting mpv. The portable v2.3.0 package enables
`nvapi-power=auto` in `mpv/mpv.conf`. The player-owned policy is independent of the
FFmpeg decoder option.

### VVdeC

`libvvdec.c` is integrated through `patches/ffmpeg-9.0.2-libvvdec.patch`. The optional mpv priority patch is `patches/mpv-0.42.0-libvvdec-priority.patch`. VVdeC's availability and thread behavior depend on the libraries and build flags used.

### AV2 / dav2d

`libavcodec/libdav2d.c` and `libavcodec/av2_parser.c` are added by `patches/ffmpeg-9.0.2-libdav2d.patch`. The integration is provided as a software decoder and parser and should be treated as build-specific rather than as upstream FFmpeg functionality.

Performance statements and test results should be taken from the individual release notes and sample hardware. The README does not claim universal performance for all devices or streams.

---

## Building From Source

These commands describe the expected Windows UCRT64/MSYS2 build layout. Paths and environment variables must be adapted to the local checkout.

### 1. Prepare MSYS2/UCRT64

```bash
pacman -Syu --noconfirm
pacman -S --needed --noconfirm git base-devel mingw-w64-ucrt-x86_64-toolchain \
    mingw-w64-ucrt-x86_64-nasm mingw-w64-ucrt-x86_64-pkgconf \
    mingw-w64-ucrt-x86_64-meson mingw-w64-ucrt-x86_64-ninja \
    mingw-w64-ucrt-x86_64-python mingw-w64-ucrt-x86_64-libass \
    mingw-w64-ucrt-x86_64-libplacebo mingw-w64-ucrt-x86_64-cmake
```

### 2. Clone and Patch FFmpeg 9.0.2

Start with a clean FFmpeg source tree and apply only the patches needed by your build:

```bash
git clone --depth 1 -b n9.0.2 https://github.com/FFmpeg/FFmpeg.git ffmpeg
cd ffmpeg

git apply ../patches/ffmpeg-9.0.2-ac4.patch
git apply ../patches/ffmpeg-9.0.2-nvjpeg2k.patch
git apply ../patches/ffmpeg-9.0.2-libvvdec.patch
git apply ../patches/ffmpeg-9.0.2-libdav2d.patch
```

Applying all four patches must be verified against the exact FFmpeg source version. If a patch is not used, omit it and the corresponding `--enable-*` configure option.

Build VVdeC before enabling `--enable-libvvdec`:

```bash
git clone --depth 1 https://github.com/fraunhoferhhi/vvdec.git
cmake -B vvdec/build -S vvdec \
    -G Ninja \
    -DBUILD_SHARED_LIBS=ON \
    -DCMAKE_INSTALL_PREFIX=/ucrt64 \
    -DVVDEC_ENABLE_LINK_TIME_OPT=OFF
ninja -C vvdec/build install
```

Configure and build FFmpeg:

```bash
./configure \
    --prefix=/install \
    --enable-shared \
    --disable-static \
    --disable-doc \
    --disable-debug \
    --enable-gpl \
    --enable-version3 \
    --enable-libvvdec \
    --enable-libdav2d

make -j$(nproc)
make install
cd ..
```

The `--enable-libdav2d` option must correspond to the installed build/configuration added by the dav2d patch. Verify `./configure --help` and the actual patch before relying on this command.

### 3. Apply mpv integration patches

```bash
git clone --depth 1 https://github.com/mpv-player/mpv.git mpv
cd mpv
git apply ../patches/mpv-0.42.0-libvvdec-priority.patch
git apply ../patches/mpv-0.42.0-nvjpeg2k-zero-copy.patch
git apply ../patches/mpv-0.42.0-nvapi-power-profile.patch
git apply ../patches/mpv-0.42.0-cuda-d3d11-interop.patch
cd ..
```

All four mpv patches are ordinary unified diffs and apply in the order shown.
The CUDA–D3D11 patch requires mpv's D3D11 and CUDA hwdec features to be
enabled by the build configuration. The portable release uses
`--gpu-api=d3d11 --hwdec=nvdec,d3d11va`.

### 4. Build mpv

```bash
export PKG_CONFIG_PATH="/install/lib/pkgconfig:$PKG_CONFIG_PATH"
export PATH="/install/bin:/ucrt64/bin:$PATH"

meson setup mpv-build mpv \
    --prefix=/install_prefix \
    --pkg-config-path=/install/lib/pkgconfig \
    -Dtests=false \
    -Dmanpage-build=disabled

ninja -C mpv-build
ninja -C mpv-build install
```

### 5. Package

For the maintained Windows workspace, package only through the versioned release
pipeline:

```powershell
powershell -ExecutionPolicy Bypass -File R:\agent\prepare_release.ps1 -Version <version>
```

This runs the preflight, regression tests, sample verification, recursive DLL
audit, and standard Deflate ZIP packaging. The historical `scripts/` packaging
helpers are no longer maintained.

---

## Verification and Reproducibility

Before reporting behavior or benchmark numbers, verify the build at runtime:

```bash
ffmpeg -hide_banner -decoders | grep -E 'jpeg2000|vvdec|dav2d|ac4'
mpv --vd=help | grep -E 'jpeg2000|vvdec|vvc|dav2d'
```

Keep the following for every release:

- exact mpv commit;
- exact FFmpeg tag/commit;
- exact VVdeC commit/tag;
- exact dav2d commit/tag;
- nvJPEG2000 runtime version;
- NVIDIA driver and GPU model;
- Windows/MSYS2 toolchain versions;
- test streams and commands.

Hardware, firmware, drivers and stream properties can change decoding behavior and performance.

---

## Authors and Licenses

- [mpv](https://github.com/mpv-player/mpv): GPLv2+ / LGPLv2.1+ components depending on build configuration.
- [FFmpeg](https://github.com/FFmpeg/FFmpeg): LGPL or GPL depending on configure options and linked components.
- AC-4 decoder implementation: [Paul B Mahol (richardpl)](https://github.com/richardpl), [librempeg](https://github.com/librempeg/librempeg).
- VVdeC / H.266-VVC: [Fraunhofer HHI](https://github.com/fraunhoferhhi/vvdec), BSD 3-Clause for VVdeC; integration patch attribution as recorded in the patch file.
- [dav2d](https://code.videolan.org/videolan/dav2d): consult its upstream license before redistribution.
- NVIDIA nvJPEG2000: proprietary NVIDIA runtime subject to NVIDIA terms; `nvjpeg2k_0.dll` is not covered by the LGPL/GPL of FFmpeg or mpv.
- [libplacebo](https://github.com/haasn/libplacebo), [libass](https://github.com/libass/libass), yt-dlp and Windows installer scripts: consult the upstream licenses and redistributable terms for each component.

The repository and packaging scripts do not grant redistribution rights for proprietary third-party binaries. Redistribute the current package only after verifying the applicable licenses and NVIDIA terms.
