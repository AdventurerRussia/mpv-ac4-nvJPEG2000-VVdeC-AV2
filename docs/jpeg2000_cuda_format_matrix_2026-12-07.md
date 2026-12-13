# CUDA JPEG 2000 format verification

Historical snapshot from 2026-12-07. The current support table and test results are in [`jpeg2000_cuda_format_matrix_2026-12-13.md`](jpeg2000_cuda_format_matrix_2026-12-13.md).

The decoder now supports direct CUDA frames for 35 verified planar output formats across GBRP, GBRAP, grayscale, YUV and YUVA 4:2:0, 4:2:2 and 4:4:4. Intermediate precision uses an in-place CUDA sample-alignment kernel. Exact precision uses direct nvJPEG2000 output.

- T48 generated and verified 90 format/precision combinations with matching frame hashes and no decoder-host transfers. Six representative formats also passed odd-dimension mpv/D3D11 playback and hash checks.
- nvJPEG2000 0.12 reports `JPEG_NOT_SUPPORTED` when parsing tested YUV 4:4:0 streams. At 8 bits native software fallback works. The tested 10- and 12-bit 4:4:0 streams also exceed the current native decoder's format support.
- Packed YA and XYZ remain on their existing paths. Their GPU interleaving and display-format support require separate implementation and verification.
- Focused verification reports are in `tests/results/jpeg2000_extended/t48.json` and `t48-odd.json`.

Run the complete format matrix using `R:\msys64\ucrt64\bin\python.exe R:\tests\test_t48_cuda_format_matrix.py`. Supply format names to select specific cases. Use `--exact --odd --player` for odd-dimension exact-precision mpv presentation checks.
