## v3.1.7 — JPEG 2000 Audit Hardening & CUDA–D3D11 Interop Validation

### Bug Fixes

#### `jpeg2000_nvjpeg` Decoder (`nvjpeg2kdec.c`, `nvjpeg2k_pack.h`)

- **A1 — Deferred `sysmem_zc_xyz12` frame mutation**: moved `frame->width`, `frame->height`, `frame->format`, `frame->data[0]`, `frame->linesize[0]`, `frame->buf[0]`, and `ff_decode_frame_props()` to run after `nvjpeg2kDecode()` succeeds instead of mutating `frame` before setup/decode.
- **A2 — Removed dead `dtoh_mutex` and unreachable branches**: removed unused `dtoh_mutex` from `NVJPEG2KThreadState` (along with its init/destroy calls) and deleted unreachable `if (tstate && !sysmem_single_sync)` lock/unlock blocks inside `if (!use_hw)`.
- **A4 — CUDA frame pitch & alignment check**: on `use_hw`, validates `frame->data[plane_map[c]] != NULL`, `linesize > 0`, `linesize >= component_width * bpp`, and `(linesize % bpp) == 0` before calling `nvjpeg2kDecode()`, falling back cleanly to software `jpeg2000` on mismatch (matching nvJPEG2000 SDK v0.12 parameter checks).
- **A7 — Overflow guard for `sysmem_gpu_xyz12`**: added explicit bounds checks on `pw`, `ph`, `packed_row`, `packed_pitch`, and `packed_total` before `cuMemAlloc`.
- **A8 — Single `_mm_sfence()` per frame**: added `nvjpeg2k_copy_plane_nt_nofence()`, `nvjpeg2k_pack_plane_data_nofence()`, and `nvjpeg2k_sfence()` so `pack_frame()` issues one `_mm_sfence()` after all planes are copied rather than once per plane.
- **A11 — Packet bounds check**: guarded `if (!avpkt->data || avpkt->size <= 0) return 0;` in `nvjpeg2k_decode_packet()`.
- **A12 — PTX cleanup**: removed dead `mov.u32 %r8,0;` initialization at `TAIL:` in `nvjpeg2k_xyz12_ptx`.

#### CUDA–D3D11 Interop (`hwdec_cuda.c`, `hwdec_cuda_d3d11.c`)

- **C1 — `prepare_xyz12_to_rgba64()` validation**: added the missing `cu->cuLaunchKernel` null check and explicit dimension/overflow guards (`w <= 0`, `h <= 0`, `w > SIZE_MAX / 8`, `pitch > SIZE_MAX / h`) before staging allocation.
- **C2 — `mapper_map()` XYZ12 source pitch check**: validated `src->stride[0] > 0`, `src->stride[0] >= width * 6`, and `(src->stride[0] & 1) == 0` before launching `xyz12_to_rgba64`.
- **C3 — `cuda_d3d11_init()` symbol checks**: added null checks for `cuGraphicsUnregisterResource`, `cuGraphicsMapResources`, `cuGraphicsUnmapResources`, and `cuGraphicsSubResourceGetMappedArray` before enabling the D3D11 interop backend.

### Tests Added

- `tests/test_t70_audit_defects.c` — confirms audit fixes A1, A2a, A2b, A4, A7, A8, A11, A12 and checks `nvjpeg2k_copy_plane_nt` byte parity across odd widths and unaligned offsets (Red: 1/9 → Green: 9/9).
- `tests/test_t71_cuda_d3d11_defects.c` / `tests/test_t71_cuda_d3d11_defects.ps1` — extracts production `prepare_xyz12_to_rgba64`, `mapper_map`, and `cuda_d3d11_init` and runs injected-fault tests for C1a/C1b, C2a–C2c, and C3a–C3d (Red: 0/9 → Green: 9/9).

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — audit fixes A1, A2, A4, A7, A8, A11, A12 and deferred `_mm_sfence()`.
- `patches/mpv-0.42.0-cuda-d3d11-interop.patch` — `cuLaunchKernel`, XYZ12 dimension/pitch, and graphics interop symbol validation.

### Verification

- **T70 / T71**: 9/9 and 9/9 passed (verified Red → Green before and after fixes).
- **Focused suites (`T24`, `T25`, `T33`, `T34`, `T44`, `T45`, `T56`, `T57`, `T69`)**: 9/9 passed.
- **CUDA–D3D11 fault & audit suites (`test_cuda_d3d11_faults.ps1`, `T31`)**: passed (9 scenarios, 0 failures).
- **Patch chains (`T27`, `T67`)**: passed (`mpv` patches apply cleanly in order; 4 FFmpeg patches reproduce all 23 changed files from `n9.0.2`).
- **Full default regression suite & JPEG 2000 sample verification**: verified via `prepare_release.ps1 -Version 3.1.7`.

### Component Versions

- **mpv**: v0.42.0-dev-g1775a4be2.
- **FFmpeg**: n9.0.2-14-g55ed69e5 / libavcodec 63.
- **nvJPEG2000**: 0.12.0.
- **VVdeC**: 3.4.0-dev (`00607ca`).
- **libdav2d**: 0.0.1 (API 1.0.0).
- **yt-dlp**: 2026.12.12.
