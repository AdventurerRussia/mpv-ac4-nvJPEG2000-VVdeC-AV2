## v1.9.8 — CUDA–D3D11 Interop Release

### New Features

#### Native CUDA–D3D11 interop

- Added `patches/mpv-0.42.0-cuda-d3d11-interop.patch`, which adds a native mpv CUDA–D3D11 backend.
- Shared D3D11 textures are registered with `cuGraphicsD3D11RegisterResource` and exposed to CUDA as mapped arrays, keeping decoded JPEG 2000 frames GPU-resident for `gpu-next`.
- CUDA stream synchronization is completed before D3D11 sampling so the interop path does not fall back to a CPU copy.

#### Automatic NVIDIA/AMD hardware profile

- The portable profile uses `gpu-api=d3d11` and ordered `hwdec=nvdec,d3d11va` without a launcher.
- NVIDIA attempts CUDA/NVDEC first; AMD and systems where CUDA cannot initialize fall through to D3D11VA.
- `hwdec-codecs=all` enables hardware decoding for the normal codec set, while `jpeg2000_nvjpeg` remains the preferred JPEG 2000 decoder with FFmpeg's regular `jpeg2000` fallback.

### Improvements

#### Portable runtime validation

- Release staging now resolves imported MinGW, FFmpeg, and decoder DLLs transitively and fails when a required runtime DLL is absent.
- This prevents incompatible substitutions such as `libiconv-2.dll` masking a required `libiconv-3.dll` import.

#### Release archive

- The Windows package remains a standard ZIP/Deflate archive built with 7-Zip maximum Deflate settings.
- Optional ECT and AdvanceCOMP candidates are accepted only after `7z t` integrity and entry-structure checks; LZMA, Deflate64, Zstandard, UPX, and executable repacking are not used.

### Verification

- Full regression: `23 PASS, 0 FAILED`.
- Sample suite: `29 PASS` (`25` GPU, `4` software-fallback checks).
- T25 on NVIDIA RTX 4070 SUPER: `jpeg2000_nvjpeg`, `cuda[gbrp12]`, successful 10-second D3D11 playback, and zero decoder DtoH/CPU-pack counters.
- T26: ordered `nvdec,d3d11va` profile and successful vendor-neutral D3D11VA H.264 playback.
- The CUDA–D3D11 patch reverse-checks cleanly against the built mpv source tree.
- Release archive validation checks DLL dependencies, `nvapi-power=auto`, empty config placeholders, no `.lua` files, no debug symbols, no repository metadata, no temporary files, and no nested archives.

### Patches Added

- `patches/mpv-0.42.0-cuda-d3d11-interop.patch` — native CUDA–D3D11 output interop for mpv.

### Component Versions

- **mpv**: `v0.42.0-dev`
- **FFmpeg**: `n9.0.2`
- **nvJPEG2000**: `0.12.0.58`
- **VVdeC**: `3.4.0-dev`
- **libdav2d**: bundled AV2 decoder integration
