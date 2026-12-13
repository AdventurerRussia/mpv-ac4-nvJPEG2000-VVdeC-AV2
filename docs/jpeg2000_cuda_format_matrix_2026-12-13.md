# JPEG 2000 CUDA zero-copy format matrix — 2026-12-13

The decoder writes the listed FFmpeg pixel formats into CUDA hardware frames. For YA, nvJPEG2000 decodes luminance and alpha into separate CUDA planes; a CUDA PTX kernel interleaves them directly into the packed frame. Successful CUDA output does not copy decoder data to system memory or use CPU packing. If CUDA frame setup or a packing kernel is unavailable, the decoder can fall back to system memory.

| Component layout | CUDA output format | Source precision mapped to that format | T48 precision coverage |
|---|---|---:|---:|
| Grayscale | `gray` | 1–8 bit | 7–8 bit |
| Grayscale | `gray10le` | 9–10 bit | 9–10 bit |
| Grayscale | `gray12le` | 11–12 bit | 11–12 bit |
| Grayscale | `gray16le` | 13–16 bit | 13–16 bit |
| Grayscale + alpha | `ya8` | 1–8 bit | **1–8 bit** |
| Grayscale + alpha | `ya16le` | 9–16 bit | **9–16 bit** |
| RGB / RGBA | `gbrp`, `gbrap` | 1–8 bit | 7–8 bit |
| RGB / RGBA | `gbrp10le`, `gbrap10le` | 9–10 bit | 9–10 bit |
| RGB / RGBA | `gbrp12le`, `gbrap12le` | 11–12 bit | 11–12 bit |
| RGB / RGBA | `gbrp16le`, `gbrap16le` | 13–16 bit | 13–16 bit |
| YUV 4:2:0, 4:2:2, 4:4:4 | matching `yuv420p`, `yuv422p`, `yuv444p` | 1–8 bit | 7–8 bit |
| YUV 4:2:0, 4:2:2, 4:4:4 | matching `*10le` formats | 9–10 bit | 9–10 bit |
| YUV 4:2:0, 4:2:2, 4:4:4 | matching `*12le` formats | 11–12 bit | 11–12 bit |
| YUV 4:2:0, 4:2:2, 4:4:4 | matching `*16le` formats | 13–16 bit | 13–16 bit |
| YUVA 4:2:0 | `yuva420p`, `yuva420p10le`, `yuva420p16le` | 1–8, 9–10, 11–16 bit | 7–8, 9–10, 11–16 bit |
| YUVA 4:2:2, 4:4:4 | matching 8-bit, `*10le`, `*12le`, `*16le` formats | 1–8, 9–10, 11–12, 13–16 bit | 7–8, 9–10, 11–12, 13–16 bit |
| DCP CIE XYZ | `xyz12le` | 12 bit | 12 bit |

## Verified YA playback

- The complete T48 decoder matrix passed **107/107** format and precision combinations with CPU/CUDA frame hashes matching and no decoder host-transfer fallback: `tests/results/jpeg2000_extended/t48.json`.
- The odd-size YA player matrix passed **16/16** combinations at 81×65: YA8 precision 1–8 and YA16LE precision 9–16. mpv presented each CUDA frame through D3D11; CUDA map, copy, and unmap operations balanced: `tests/results/jpeg2000_extended/t48-odd-targeted-player.json`.
- The comparison uses independent software-decoder and CUDA-decoder frames. The mpv run also checks that a CUDA frame reaches the renderer and that playback completes successfully.

## Known limitation

nvJPEG2000 0.12 rejects tested JPEG 2000 4:4:0 streams, so those streams cannot use this CUDA zero-copy path. Eight-bit 4:4:0 can use the native software fallback; the tested 10- and 12-bit 4:4:0 streams are also unsupported by the native decoder. Other formats not listed here are not claimed as verified by this matrix.

The historical 2026-12-07 matrix is retained in `docs/jpeg2000_cuda_format_matrix_2026-12-07.md`.
