## v2.6.0 — JPEG 2000 Decoder Correctness & Performance Release

### Bug Fixes

#### Frame Properties, Discard Handling, and Threading
- Fix `AV_PKT_FLAG_DISCARD` handling on the software fallback path: `sw_fallback()` now reports `*got_frame = 0` and returns `avpkt->size` when the internal `jpeg2000` decoder returns `AVERROR(EAGAIN)`, preventing `av_assert0(consumed != AVERROR(EAGAIN))` aborts in `libavcodec/decode.c`.
- Call `ff_decode_frame_props(avctx, frame)` on the CUDA zero-copy path so hardware frames preserve `pts`, `duration`, `sample_aspect_ratio`, `opaque`, side data, and `AV_PKT_FLAG_DISCARD`.
- Implement `nvjpeg2k_update_thread_context()` (`UPDATE_THREAD_CONTEXT`) and call `ff_thread_finish_setup(avctx)` after `nvjpeg2k_prepare_hw_frames()` so all frame-threading workers share a single `AVHWFramesContext` instead of triggering per-frame filter graph reconfigurations.
- Prevent `N × N` thread multiplication in `sw_fallback()` by setting `ctx->sw->thread_count = 1` when `FF_THREAD_FRAME` is active and preserving explicit `-threads 1` instead of turning it into `0` (auto).

#### JP2 Boxes, NLT Detection, and Resource Cleanup
- Parse JP2 `pclr`/`cmap` (palette), non-identity `cdef` (channel definition), and `res` (`resc`/`resd` resolution) boxes in `parse_jp2_boxes()`: fall back to software decoding for palette/remapped-channel JP2 streams and propagate `res` box SAR to `avctx->sample_aspect_ratio`.
- Fix `parse_hints()` NLT marker pre-scan to match ISO/IEC 15444-2 (`0xFF76`, `Cnlt(2), BDnlt(1), Tnlt(1)`) and stop mutating `sig.has_nlt3` at runtime so sticky software fallback persists across identical frames.
- Update `test_t49_nlt_sticky.c` to emit the corrected `0xFF76` NLT marker layout.
- Clear `avctx->hw_frames_ctx` on the `!use_hw` system-memory branch when kernel preparation falls back, and skip `PrimaryCtxRelease` during `close()` when `retain_cuda_dlls` is set after a failed synchronization.

### Improvements

#### CUDA & System-Memory Throughput
- Vectorize the `pack_xyz12` CUDA PTX kernel to process 4 horizontal pixels per thread using 64-bit coalesced loads and stores (`ld.global.u64` / `st.global.u64`).
- Use `nvjpeg2kCreateV2()` with per-context caching CUDA device and pinned host allocators (`nvjpeg2kDeviceAllocatorV2_t` / `nvjpeg2kPinnedAllocatorV2_t`) to eliminate blocking `cuMemAlloc` / `cuMemFree` / `cuMemAllocHost` driver calls inside `nvjpeg2kDecode()`.
- Overlap `ff_decode_frame_props()` and `set_color_metadata()` before `StreamSynchronize()` on the CUDA path, and size `nvjpeg2k_compute_pool_size()` for `FF_THREAD_FRAME` worker counts.
- Add GPU-packed `XYZ12LE` system-memory path (`pack_xyz12_cuda_buf()` + single pinned `cuMemcpyDtoHAsync` + `av_image_copy_plane()`) when the CUDA packing kernel is available.

#### Performance (NVIDIA GeForce RTX 4070 SUPER)

Measured on `[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv` (`1998×1080`, `xyz12le`, 480 frames, 3-run median):

| Workload | Before (v2.5.0) | After (v2.6.0) | Change |
|---|---:|---:|---:|
| CUDA `threads=6`, median | 435.15 FPS | 456.63 FPS (peak 482.53 FPS) | +4.9% (peak +10.9%) |
| CUDA `threads=4`, median | 401.48 FPS | 442.36 FPS | +10.2% |
| SYSMEM `threads=4`, median | 145.73 FPS | 159.18 FPS | +9.2% |
| SYSMEM `threads=1`, median | — | 174.08 FPS | — |

Three-run average on the final v2.6.0 build (480 frames): CUDA `threads=6` **461.26 FPS**, SYSMEM `threads=1` **168.12 FPS**, SYSMEM `threads=4` **154.43 FPS**.

### Patches Updated

- `patches/ffmpeg-9.0.2-nvjpeg2k.patch` — Includes all v2.6.0 correctness fixes, `nvjpeg2kCreateV2` caching allocators, vectorized `pack_xyz12` PTX, shared frame-thread `AVHWFramesContext`, JP2 box handling, and GPU-packed `XYZ12LE` system-memory output.

### Component Versions

- **mpv**: v0.42.0-dev-gd62a98e24-dirty
- **FFmpeg**: n9.0.2-6-g0d0654b1
- **nvJPEG2000**: 0.12.0
- **libplacebo**: v7.387.0
- **NVIDIA GPU / driver**: GeForce RTX 4070 SUPER / 621.47
