## v1.9.9 — CUDA–D3D11 Interop Correctness and Patch Reproducibility

### Bug Fixes

#### Frame-scoped CUDA–D3D11 ownership

- D3D11 textures are mapped immediately before each CUDA copy and unmapped immediately after it, providing the graphics/CUDA ownership handoff required for repeated frame writes.
- The mapped CUDA array is refreshed for each frame instead of being reused after the initialization-time map/unmap cycle.
- Partial initialization now clears `CUgraphicsResource` after unregistering it, preventing a second unregister during mapper teardown.

#### CUDA device selection

- The D3D11 interop backend now validates an explicit `cuda.decode-device` against the D3D11 display adapter.
- An incompatible device selection is rejected with a diagnostic instead of being silently ignored; automatic selection remains bound to the D3D11 display GPU.

### Improvements

#### Reproducible mpv patch chain

- Regenerated the CUDA–D3D11, NVAPI power-profile, and libvvdec-priority patches as clean UTF-8 unified diffs.
- Removed captured Git diagnostics and unrelated hunks from the CUDA–D3D11 patch.
- Added T27, which applies all four published mpv patches to a clean source worktree in release order.
- The release README now uses `git apply` consistently for all four raw unified diffs.

### Verification

- Full regression: `24 PASS, 0 FAILED`, including T25, T26, and T27.
- Sample suite: `29 PASS` (`25` GPU, `4` software-fallback checks).
- T25 on NVIDIA RTX 4070 SUPER: `jpeg2000_nvjpeg`, `cuda[gbrp12]`, successful 10-second D3D11 playback, and zero decoder DtoH/CPU-pack counters.
- T26: ordered `nvdec,d3d11va` profile and successful vendor-neutral D3D11VA H.264 playback.
- T27: all mpv patches passed clean-tree `git apply --check` and application in release order.
- No physical AMD adapter was available on the validation host; AMD behavior remains covered by the vendor-neutral D3D11VA path and fallback configuration test.

### Patches Updated

- `patches/mpv-0.42.0-cuda-d3d11-interop.patch` — frame-scoped CUDA–D3D11 resource synchronization and cleanup.
- `patches/mpv-0.42.0-nvapi-power-profile.patch` — clean standalone NVAPI integration patch.
- `patches/mpv-0.42.0-libvvdec-priority.patch` — clean raw unified diff for libvvdec priority.

### Component Versions

- **mpv**: `v0.42.0-dev`
- **FFmpeg**: `n9.0.2`
- **nvJPEG2000**: `0.12.0.58`
- **VVdeC**: `3.4.0-dev`
- **libdav2d**: bundled AV2 decoder integration
