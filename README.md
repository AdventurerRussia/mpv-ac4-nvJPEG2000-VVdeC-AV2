**English** · [Русский](README.ru.md)

# MPV-Andromeda — AC-4, NVIDIA nvJPEG2000, VVdeC, Dav1d & AV2 (Windows x64)

[![Download](https://img.shields.io/badge/download-latest%20release-blue?style=flat-square)](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases/latest)
[![Dolby AC-4](https://img.shields.io/badge/audio-Dolby%20AC--4-success?style=flat-square)](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319001/01.03.01_60/ts_10319001v010301p.pdf)
[![NVIDIA nvJPEG2000](https://img.shields.io/badge/video-NVIDIA%20nvJPEG2000-76B900?style=flat-square&logo=nvidia&logoColor=white)](https://developer.nvidia.com/nvjpeg2000)
[![H.266 / VVC](https://img.shields.io/badge/video-H.266%20%2F%20VVC-2962FF?style=flat-square)](https://github.com/fraunhoferhhi/vvdec)
[![AV1 / dav1d](https://img.shields.io/badge/video-AV1%20%2F%20dav1d-5B6CFF?style=flat-square)](https://github.com/videolan/dav1d)
[![AV2 / dav2d](https://img.shields.io/badge/video-AV2%20%2F%20dav2d-FF6D00?style=flat-square)](https://code.videolan.org/videolan/dav2d)
[![Windows x64](https://img.shields.io/badge/platform-Windows%20x64-informational?style=flat-square)](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases)

A custom **Windows x64 build of [mpv](https://github.com/mpv-player/mpv)** that combines a patched FFmpeg multimedia pipeline with five optional/custom decoding capabilities:

- **Dolby AC-4 audio** — native decoding integrated into a custom FFmpeg build, including stereo and multichannel presentations.
- **JPEG 2000 video on NVIDIA GPUs** — an optional CUDA-based decoder powered by NVIDIA `nvJPEG2000`, with automatic software fallback and GPU-resident output for supported RGB, YUV, grayscale, alpha and Digital Cinema XYZ layouts.
- **H.266 / VVC video** — software decoding through Fraunhofer HHI VVdeC (`libvvdec`). An mpv priority patch makes VVdeC preferred over the FFmpeg native `vvc` decoder when no suitable hardware decoder is available; `vvc` remains available and can be forced with `--vd=vvc`.
- **AV1 video (`dav1d`)** — software decoding through VideoLAN `dav1d` 1.6.0 (`libdav1d`), statically linked into FFmpeg. The separate `mpv-0.42.0-dav1d-priority.patch` puts `libdav1d` first for normal AV1 selection. In this FFmpeg build, the native `av1` decoder is hardware-only and is selected when a compatible hardware backend is available.
- **AV2 video (`dav2d`)** — software decoding through VideoLAN `dav2d` (`libdav2d`), statically linked into FFmpeg with an AV2 parser and IVF, Matroska and MP4 container registration.

Exact component versions and source commits are recorded in the release notes.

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

The upstream FFmpeg codebase provides AC-4 stream demuxing but does not include this build's AC-4 audio decoder. The decoder is based on the implementation from [Paul B Mahol (richardpl)](https://github.com/richardpl) in [librempeg](https://github.com/librempeg/librempeg), adapted for the FFmpeg 9.0 `FFCodec` and `FFCodecParser` APIs.

### NVIDIA nvJPEG2000

The optional `jpeg2000_nvjpeg` decoder uses NVIDIA nvJPEG2000 and the CUDA driver API to decode supported JPEG 2000 streams on the GPU. The Windows portable profile selects it first with `--vd=jpeg2000_nvjpeg`; mpv then keeps the regular FFmpeg `jpeg2000` decoder as a fallback on AMD or when CUDA is unavailable. For video hardware acceleration the profile uses `--gpu-api=d3d11 --hwdec=d3d11va,nvdec`: ordinary codecs use D3D11VA first, while the CUDA-only JPEG 2000 hardware configuration automatically selects NVDEC without a launcher.

The native mpv CUDA–D3D11 output path is provided by
`patches/mpv-0.42.0-cuda-d3d11-interop.patch`. It maps shared D3D11 textures
to CUDA arrays for `gpu-next`, preserving GPU residency on NVIDIA while
retaining the ordered D3D11VA fallback for non-NVIDIA adapters.

GPU support is intentionally conditional. Unknown subsampling, signed components, precisions outside 1–16, unsupported non-linear transforms and non-zero image/tile offsets fall back to the software decoder. Unsupported streams are handled using the fallback logic in `src/nvjpeg2kdec.c`; a single bad/corrupt packet is not assumed to permanently disable all GPU decoding.

#### CUDA zero-copy output

The verified GPU-resident output formats include:

- Planar RGB (GBRP), RGB with alpha (GBRAP), and grayscale at 8, 10, 12, and 16 bits.
- Planar YUV 4:2:0, 4:2:2, and 4:4:4 at 8, 10, 12, and 16 bits.
- Planar YUV with alpha (YUVA) at the same output depths, except YUVA 4:2:0 uses 8-, 10-, and 16-bit output containers. Sources with 11- or 12-bit YUVA 4:2:0 use the 16-bit container.

For intermediate sample precisions, a CUDA kernel aligns samples directly in GPU memory. Packed grayscale with alpha (`YA8` and `YA16LE`) is also supported. Supported frames can pass from the decoder to the D3D11 renderer without a decoder-side GPU-to-CPU transfer or CPU packing step. Digital Cinema `XYZ12LE` frames remain in CUDA memory and are converted to `RGBA64` on the GPU for D3D11 presentation. Tested 4:4:0 streams are rejected by nvJPEG2000 0.12 and fall back to software decoding. FFmpeg also lacks a standard 16-bit YUV 4:4:0 pixel format.

If CUDA frame allocation fails, decoding can continue on the GPU with output transferred to system memory; a decoder flush allows CUDA frame allocation to be attempted again. This is separate from software decoding fallback. System-memory `XYZ12LE` output can use pooled pinned host buffers to avoid an extra host copy.

The decoder preserves embedded JP2 ICC profiles and Digital Cinema XYZ color metadata, including on the software fallback path. For raw three-component JPEG 2000 without explicit JP2 color metadata, `auto` interprets ambiguous full-resolution components as RGB. If a known YCbCr stream has a recognized container matrix, select `--vd-lavc-o=jp2_yuv_hint=container` in mpv or `-jp2_yuv_hint container` in FFmpeg. Explicit JP2 color metadata and Cinema XYZ detection take priority; `jp2_yuv_hint=rgb` forces RGB when explicit JP2 color metadata is absent.

#### JPEG 2000 thread autotuning

The portable package automatically loads `scripts/jpeg2000_autotune.lua`. Before decoder initialization it classifies local JPEG 2000 files and selects the CUDA/D3D11 path (`hwdec=nvdec`, `gpu-api=d3d11`, `gpu-context=d3d11`), then restores the configured profile at file end. For eligible local JPEG 2000 files, it uses the bundled FFmpeg tools to probe GPU decoding with several thread counts, pauses playback while the first uncached measurement runs, applies a result to `hwdec-threads`, and can cache it in `mpv/jpeg2000-thread-cache.json` for similar stream and GPU profiles. The same reviewed script detects local ProRes before decoder initialization and temporarily selects mpv's Vulkan Video path (`hwdec=vulkan`, `gpu-api=vulkan`, `gpu-context=winvk`), restoring the configured options when playback ends. Press **F1** to show or hide the JPEG 2000 report, including probe results, decoder transfer evidence, live renderer status, NVAPI power-profile status and available NVIDIA telemetry. Probe transfer counters and live renderer status describe separate stages of playback.

Autotuning and codec-specific detection require the portable player's `ffmpeg.exe` and `ffprobe.exe`; without them the script leaves the configured options unchanged instead of selecting another copy from `PATH`. The `d3d11va,nvdec` list still lets mpv select the CUDA-only JPEG 2000 hardware configuration automatically when the early guard is unavailable. `nvidia-smi.exe` is optional and is used for telemetry. During an uncached JPEG 2000 probe the GUI samples NVIDIA hardware once per second. When the core thread tests finish, the report closes and sampling stops; pressing F1 later can show the last report and resume sampling while it is visible. Vulkan Video support remains dependent on the installed GPU driver; when the ProRes Vulkan decoder cannot initialize, mpv follows its normal software fallback. Set `prores_vulkan=no` in `script-opts/jpeg2000-autotune.conf` to disable the automatic ProRes switch. The script respects a manual thread-count change made during playback.

For AV1, the mpv decoder priority layer prefers `libdav1d` when the user has not explicitly selected a decoder. The native FFmpeg `av1` decoder in this build is hardware-only and can be used when a compatible hardware backend is available. With `hwdec=no`, `libdav1d` is the software decoder. An explicit `--vd=av1` selection is preserved and requests that native hardware decoder.

#### ProRes Vulkan Video

The release profile uses D3D11 for ordinary playback. Opening a local ProRes file invokes the reviewed script before mpv creates the decoder, so supported NVIDIA drivers can use Vulkan Video without a separate launcher or per-file profile. The renderer is returned to the portable D3D11 defaults when the file ends or the next file starts.

### Fraunhofer VVdeC for H.266 / VVC

[VVdeC](https://github.com/fraunhoferhhi/vvdec) is integrated into FFmpeg as `libvvdec`. The accompanying mpv patch prefers `libvvdec` over the native `vvc` decoder when no suitable hardware decoder is available. The native decoder remains selectable with `--vd=vvc`.

### VideoLAN dav2d for AV2

[dav2d](https://code.videolan.org/videolan/dav2d) is integrated as `libdav2d`, statically linked into FFmpeg. It supports the formats and metadata implemented by this integration and registers an AV2 parser and common IVF, Matroska and MP4 container identifiers.

### VideoLAN dav1d 1.6.0 for AV1

[dav1d](https://github.com/videolan/dav1d) 1.6.0 is built as a static library and enabled in FFmpeg with `--enable-libdav1d`. This adds the `libdav1d` AV1 decoder to the portable build without a separate dav1d DLL. The native FFmpeg `av1` decoder remains available for comparison and for explicit selection with `--vd=av1`.

The targeted performance test `tests/test_t90_dav1d_av1_benchmark.ps1` compares the hardware-only native `av1` path (`-hwaccel auto`) with software-only `libdav1d` (`-hwaccel none`). It tries 1, 2, 4, 8 and automatic thread counts, repeats each mode, records the selected hardware backend, checks the decoded frame count, and reports median, maximum and minimum FPS. Run it with:

```powershell
powershell -ExecutionPolicy Bypass -File .\agent\run_all_tests.ps1 -Only T90
```

Use `-InputPath`, `-Frames` and `-Runs` with the test script directly to benchmark another AV1 file or a longer sample. Results are written to `tests/results/dav1d_av1_benchmark/latest/`.

Component version numbers and upstream commits should be treated as build-specific values. Exact source versions used for a release are documented in that release's notes.

### Components

| Component | Role |
|---|---|
| [mpv](https://github.com/mpv-player/mpv) | Media player |
| [FFmpeg](https://github.com/FFmpeg/FFmpeg) | Patched decoding and media framework |
| [VVdeC](https://github.com/fraunhoferhhi/vvdec) | H.266 / VVC software decoder |
| [dav1d](https://github.com/videolan/dav1d) | AV1 software decoder 1.6.0; statically linked in the portable build |
| [dav2d](https://code.videolan.org/videolan/dav2d) | AV2 software decoder; statically linked in the portable build |
| [libplacebo](https://github.com/haasn/libplacebo) | GPU rendering and video processing |
| [libass](https://github.com/libass/libass) | Subtitle rendering |
| [NVIDIA nvJPEG2000](https://developer.nvidia.com/nvjpeg2000) | JPEG 2000 GPU decoder runtime (`nvjpeg2k_0.dll`) |
| [yt-dlp](https://github.com/yt-dlp/yt-dlp) | Online media playback support |

---

## Download Prebuilt Release (Portable)

Ready-to-use portable packages for Windows x64 are available in the [Releases](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases) section.

Download the Windows x64 ZIP from the [latest release](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases/latest), extract it, and run `mpv.exe`. The archive contains the required runtime DLLs; NVIDIA GPU decoding additionally requires a compatible NVIDIA driver. Software fallback remains available when CUDA is unavailable.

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
├── ffmpeg.exe
├── ffprobe.exe
├── mpv.com
├── mpv.exe
├── yt-dlp.exe
├── nvjpeg2k_0.dll
├── libvvdec.dll
└── *.dll
```

`scripts/` contains the bundled JPEG 2000 autotuner and ProRes Vulkan selector, which mpv loads automatically. `script-opts/`, `fonts/`, and `shaders/` are available for user configuration. The exact contents of an archive can be checked after extraction.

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

The default is `-nvapi_pstate -1`: the FFmpeg decoder does not modify the
persistent NVIDIA driver profile implicitly. Player-level policy and restart
handling must explicitly opt in to power-profile changes.

NVAPI behavior depends on driver support and privileges. Status messages may report that a setting was written but not verified for the current executable/profile.

The companion mpv integration is provided by `patches/mpv-0.42.0-nvapi-power-profile.patch`.
It adds `--nvapi-power=off|auto|max` (default `off`). In `auto` mode, JPEG 2000
selects Prefer Maximum Performance and other codecs select Adaptive. The player
uses an executable-owned profile and a restart guard when
the profile must be activated by restarting mpv. The portable package enables
`nvapi-power=auto` in `mpv/mpv.conf`. The player-owned policy is independent of the
FFmpeg decoder option. The NVIDIA driver profile is persistent, and mpv may
restart to activate a changed mode. Use `--nvapi-power=off` to disable the
player's power-profile management.

### VVdeC

`libvvdec.c` is integrated through `patches/ffmpeg-9.0.2-libvvdec.patch`. The separate mpv priority patches `patches/mpv-0.42.0-libvvdec-priority.patch` and `patches/mpv-0.42.0-dav1d-priority.patch` prefer `libvvdec` for VVC and `libdav1d` for AV1 respectively when no decoder was explicitly selected. The exact VVdeC source revision used for the maintained build is recorded in [`third_party/vvdec.lock.json`](third_party/vvdec.lock.json). VVdeC's availability and thread behavior depend on the libraries and build flags used.

### AV2 / dav2d

`libavcodec/libdav2d.c` and `libavcodec/av2_parser.c` are added by `patches/ffmpeg-9.0.2-libdav2d.patch`. The integration is provided as a software decoder and parser and should be treated as build-specific rather than as upstream FFmpeg functionality.

Performance statements and test results should be taken from the individual release notes and sample hardware. The README does not claim universal performance for all devices or streams.

---

## Building From Source

These commands outline the Windows UCRT64/MSYS2 build; they are not a complete standalone build recipe. Install compatible dependencies, select the source revisions used by the desired build, and adapt paths and configure options to the local environment. The release repository does not include the full maintained workspace, toolchain or test media.

### 1. Prepare MSYS2/UCRT64

```bash
pacman -Syu --noconfirm
pacman -S --needed --noconfirm git base-devel mingw-w64-ucrt-x86_64-toolchain \
    mingw-w64-ucrt-x86_64-nasm mingw-w64-ucrt-x86_64-pkgconf \
    mingw-w64-ucrt-x86_64-meson mingw-w64-ucrt-x86_64-ninja \
    mingw-w64-ucrt-x86_64-python mingw-w64-ucrt-x86_64-libass \
    mingw-w64-ucrt-x86_64-libplacebo mingw-w64-ucrt-x86_64-cmake \
    mingw-w64-ucrt-x86_64-dav1d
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

Build the pinned VVdeC revision before enabling `--enable-libvvdec`:

```bash
git clone https://github.com/fraunhoferhhi/vvdec.git
git -C vvdec checkout --detach 87e001ab2f0620798143982fb32032834e5c8cd4
cmake -B vvdec/build -S vvdec \
    -G Ninja \
    -DBUILD_SHARED_LIBS=ON \
    -DCMAKE_INSTALL_PREFIX=/ucrt64 \
    -DVVDEC_ENABLE_LINK_TIME_OPT=OFF
ninja -C vvdec/build install
```

Install compatible dav1d and dav2d builds and their `dav1d.pc` / `dav2d.pc` files before enabling `--enable-libdav1d` and `--enable-libdav2d`; FFmpeg configure checks them with `pkg-config`. Ensure the VVdeC, dav1d and dav2d headers, libraries and pkg-config files are visible to the UCRT64 toolchain. Configure and build FFmpeg:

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
    --enable-libdav1d \
    --enable-libdav2d

make -j$(nproc)
make install
cd ..
```

The `--enable-libdav1d` option requires dav1d 1.6.0 (or a compatible 1.x build) and its `dav1d.pc` file. The `--enable-libdav2d` option must correspond to the installed build/configuration added by the dav2d patch. Verify `./configure --help`, `pkg-config --modversion dav1d`, and the actual patches before relying on this command.

### 3. Apply mpv integration patches

```bash
git clone https://github.com/mpv-player/mpv.git mpv
cd mpv
git checkout b7b815eabe3beb235afb02a209cd080a5053eca3
git apply ../patches/mpv-0.42.0-libvvdec-priority.patch
git apply ../patches/mpv-0.42.0-dav1d-priority.patch
git apply ../patches/mpv-0.42.0-nvjpeg2k-zero-copy.patch
git apply ../patches/mpv-0.42.0-nvapi-power-profile.patch
git apply ../patches/mpv-0.42.0-av2.patch
git apply ../patches/mpv-0.42.0-cuda-d3d11-interop.patch
cd ..
```

All six mpv patches are ordinary unified diffs and apply in the order shown to the checked-out base above. The VVdeC and Dav1d priority patches are separate and both edit `common/codecs.c`, so apply the Dav1d patch after the VVdeC patch. The AV2 demux/timing changes are kept separate from the CUDA-D3D11 interop patch. Verify the patch chain when changing the base revision.
The CUDA–D3D11 patch requires mpv's D3D11 and CUDA hwdec features (and
`ffnvcodec` headers) to be enabled by the build configuration. The portable
release configures `mpv/mpv.conf` with `vd=jpeg2000_nvjpeg`,
`hwdec=d3d11va,nvdec`, `hwdec-codecs=all`, `vo=gpu-next`, `gpu-api=d3d11`,
`gpu-context=d3d11`, and `nvapi-power=auto`.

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

For the maintained Windows workspace (which is separate from a standalone clone), build the current artifacts first and package through the release pipeline:

```powershell
powershell -ExecutionPolicy Bypass -File R:\agent\build_and_test.ps1 -Target All -BuildOnly
powershell -ExecutionPolicy Bypass -File R:\agent\prepare_release.ps1 -Version <version>
```

This runs the preflight, regression tests, sample verification, recursive DLL
audit, and standard Deflate ZIP packaging. Historical one-off packaging
helpers are no longer maintained; release builds use the scripts under
`agent/` (while `scripts/` holds the bundled `jpeg2000_autotune.lua` autotuner and ProRes selector).

---

## Verification and Reproducibility

Before reporting behavior or benchmark numbers, verify the build at runtime:

```bash
ffmpeg -hide_banner -decoders | grep -E 'jpeg2000|vvdec|dav1d|av1|dav2d|ac4'
mpv --vd=help | grep -E 'jpeg2000|vvdec|vvc|dav1d|av1|dav2d'
```

Keep the following for every release:

- exact mpv commit;
- exact FFmpeg tag/commit;
- exact VVdeC commit/tag;
- exact dav1d version/commit/tag;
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
