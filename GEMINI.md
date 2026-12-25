# mpv AC-4 & nvJPEG2000 Project Guide

## 1. Project Overview & Architecture
This project is an advanced Windows x64 multimedia playback stack based on **mpv** and **FFmpeg 9.0.2 ("Lei")** with custom high-performance decoders:
1. **`jpeg2000_nvjpeg`**: GPU-accelerated JPEG 2000 video/image decoder utilizing NVIDIA's `nvJPEG2000` (dynamic runtime loading via `nvcuda.dll` and `nvjpeg2k_0.dll`). Supports 8/10/12/16-bit, YUV/RGB/XYZ, sub-sampling, and seamless software fallback.
2. **`ac4`**: Dolby AC-4 audio decoder with Dolby Atmos / immersive audio bitstream parsing.
3. **`libvvdec`**: Fraunhofer HHI VVdeC software decoder for next-gen H.266 / VVC video, patched into mpv with automatic fallback priority over native VVC.
4. **`libdav2d`**: VideoLAN `dav2d` software decoder for next-gen AV2 video (statically linked into `avcodec-63.dll` from `R:\src\dav2d`), with `av2_parser` and IVF (`AV02`) / Matroska (`V_AV2`) / MP4 (`av02`) container support.

---

## 2. Environment & Virtual Drive Setup
- **Subst Drive `R:\`**: All build scripts, include paths, and tests assume the project root is mounted as drive `R:\`.
  - Mount command: `subst R: "C:\Users\overe\Desktop\mpv ac-4"` (or run `mount-subst.bat`).
  - If a shell restarts and `R:\` is missing, re-run `subst R: "C:\Users\overe\Desktop\mpv ac-4"` (or run scripts that dot-source `R:\agent\env.ps1`).
  - **Path-space & Windows loader gotchas**:
    - Always build and run from `R:\` (or `/r/` in MSYS2). The physical path `C:\Users\overe\Desktop\mpv ac-4` contains a space, which breaks `windres` and some build steps.
    - **Always** invoke MSYS2/GCC/Make/Ninja through `R:\agent\msys.ps1` instead of calling `R:\msys64\usr\bin\bash.exe` or `gcc` directly. `msys.ps1` sources `agent/env.ps1` (mounts `R:\`, sets `TEMP/TMP=R:\tmp`, `HOME=/r/home`, `XDG_CACHE_HOME=/r/cache`) and temporarily stages GCC/UCRT runtime DLLs beside `cc1.exe` and `x86_64-w64-mingw32/bin` so Windows child-process loading succeeds without touching the player distribution.
    - For compiled C tests that link against FFmpeg DLLs (e.g. `test_t12_pixfmt.exe`), run via `R:\agent\run_all_tests.ps1` — it stages the test `.exe` beside `R:\install\bin\*.dll` in a temporary directory so Windows never fails DLL lookup from `PATH`.
- **Toolchain (MSYS2 UCRT64)**:
  - Toolchain root: `R:\msys64` (GCC `16.2.0`, Ninja `1.13.2`, CMake `4.4.5`, MSYS Python `3.14.10`).
  - **GitHub CLI (`gh`)**: Not installed. Git pushes use Git Credential Manager;
    GitHub Releases are created through the GitHub API using the stored credential.
  - **Git repositories**: `R:\` itself is **not** a git repo. The git repos are `R:\src\ffmpeg-upstream\`, `R:\src\mpv\`, and `R:\mpv-ac4-repo\`.
  - To execute build commands in the MSYS2 UCRT64 environment from PowerShell/cmd, use:
    `powershell -ExecutionPolicy Bypass -File R:\agent\msys.ps1 '<command>'`
    *(Use single quotes in PowerShell when passing `$(nproc)` or `$var` so PowerShell does not expand them before bash sees them, e.g. `'cd /r/src/ffmpeg-upstream && make -j$(nproc)'`)*.

---

## 3. Core Source Locations & Workflow
- **Active decoder source**: `R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c` and `R:\src\ffmpeg-upstream\libavcodec\nvjpeg2k_loader.h`.
- **mpv source & build**: `R:\src\mpv\` (patched with `patches/mpv-0.42.0-*.patch`), built into `R:\mpv-build-cuda-short\mpv.exe` via `powershell -ExecutionPolicy Bypass -File R:\agent\msys.ps1 'ninja -C /r/mpv-build-cuda-short'`.
- **Full FFmpeg rebuild** (when editing files beyond `nvjpeg2kdec.c`, e.g. `hwcontext_cuda.c`, `ac4dec.c`, `libvvdec.c`, `libdav2d.c`): `powershell -ExecutionPolicy Bypass -File R:\agent\msys.ps1 'cd /r/src/ffmpeg-upstream && make -j$(nproc) && make install'`.
- **Repository mirror**: `R:\mpv-ac4-repo\` (push changes here to publish to
  `https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2`).
- **Installed nvJPEG2000 SDK headers** (for verifying structs/prototypes): `C:\Program Files\NVIDIA nvJPEG2K\v0.12\include\nvjpeg2k.h`.
- Python 3.13 used by NVAPI/read-only helpers: `C:\Users\overe\.local\bin\python3.13.exe`.
- Verified host tools: GCC `16.2.0`, Ninja `1.13.2`, CMake `4.4.5`, Nsight
  Systems `2025.4.1.0`, and PresentMon `1.9.12728.0`.
- **Fast Build Cycle (`nvjpeg2kdec.c`)**:
  1. Edit `R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c`.
  2. Run `powershell -ExecutionPolicy Bypass -File R:\agent\fast_rebuild_nvjpeg.ps1` (~15s incremental compile & deploy to `R:\install\bin\` and `R:\MPV PLAYER AC-4\`; note it sets `+h` hidden attribute on `MPV PLAYER AC-4\avcodec-63.dll`, so use `Get-ChildItem -Force`).
  3. Run tests with `powershell -ExecutionPolicy Bypass -File R:\agent\run_all_tests.ps1`.
  4. Verify sample media with `powershell -ExecutionPolicy Bypass -File R:\agent\test_samples_nvjpeg.ps1`.
  5. Sync patch and commit: `powershell -ExecutionPolicy Bypass -File R:\agent\update_nvjpeg_patch.ps1`.

### Test Runtime DLL Preflight (Mandatory)

- Never treat a direct launch of a DLL-dependent test from `R:\tests` as a valid runtime check. Windows may not resolve the FFmpeg/MinGW dependency tree from the test directory, even when the DLLs are present in `R:\install\bin`.
- `agent\run_all_tests.ps1` is the canonical launcher. It automatically loads `agent\env.ps1`, verifies that `R:\tests` is mounted, and stages the test executable beside the complete `R:\install\bin\*.dll` set before running DLL-dependent tests.
- If a test returns `0xC0000135` / `-1073741515`, classify it first as a runtime-DLL resolution failure. Re-run it from a temporary staging directory containing the executable and all `R:\install\bin\*.dll`; do not classify it as a decoder failure until the staged run has started successfully.
- A missing `R:` drive or missing test directory is an environment failure. The runner must stop with an explicit error and must never report `0 PASSED, 0 FAILED` as if a test suite had completed.
- Any new DLL-dependent test must be added to the runner's staging list and must be verified with the same staged launch path. The test report must record both the staging method and the exit code.
- Capture each test's exit code immediately after execution, before staging cleanup. Report hardware-dependent skips separately from passes and treat missing required fixtures or integration scripts as failures.
- Legacy C model tests exercise their local implementations. Use DLL, CLI, and player integration tests to establish production decoder behavior. The complete inventory and coverage limitations are recorded in `docs/jpeg2000_test_audit_2026-12-07.md`.
- The latest full default run (2026-12-25, v3.1.7) completed 60 suites: 36 C/API tests and 24 integration/extended/matrix and release-guard suites, with 60 passed, 0 failed, and 0 skipped. The default includes T59 SDK ABI comparison, T60's 200,000 parser mutations, T67's four-patch FFmpeg reconstruction, T68's release-guard negatives, T69's pinned frame pool unit tests, T70's JPEG 2000 audit defect regressions (A1/A2/A4/A7/A8/A11/A12), and T71's CUDA–D3D11 interop fault tests (C1–C3). T60 reported `memory-check mode: none` and warned that no memory error detector was active; its PASS covers parser/fuzz checks, not sanitizer-backed memory safety. T54 frame-thread parity, T57 decode-overlap checks, T58 JPEG 2000 release performance comparison, and T61 fault injection are targeted with `-Only`. T61 requires a separately built FI DLL. T32, T38, T43, and T46 remain opt-in with `-IncludeLifecycle`, `-IncludeSoak`, `-IncludeBenchmark`, and `-IncludeVramSoak`. T58 is also available with `-IncludePerformanceComparison` and is intentionally excluded from default and routine release runs. It compares a release ZIP with the candidate portable runtime on system-memory and CUDA FFmpeg decode paths plus mpv CUDA/D3D11 playback, and writes Markdown, JSON, CSV, and per-run logs under `tests/results/jpeg2000_performance/<baseline>-vs-<candidate>/`. Supply `-PerformanceInputPath`, `-PerformanceBaselineVersion`, and `-PerformanceCandidateVersion` to select the input and versions. Use `-ForceRecompile` to rebuild C tests and `-VramSoakSeconds 300` to set the T46 duration.
- `agent/prepare_codec_matrix.ps1` is the one-time fixture preparation tool. It creates 5-second JPEG2000 and VVC files and a 5-second AV2 remux under `samples/codec_matrix/`; it is never called by the general test runner.
- `tests/test_t30_codec_matrix.ps1` is player-only: it verifies fixture SHA-256 values, stages the rebuilt `mpv.exe` with the complete portable DLL set, and plays the prebuilt JPEG2000, VVC and AV2 fixtures for a maximum of 5 seconds. It never invokes FFmpeg or encodes during a test. It writes `tests/results/codec_matrix/latest/latest.md` and `latest.json`.

---

### Reusable Automation (Mandatory Entry Points)

- `agent/doctor.ps1` is the development environment diagnostic. It loads `env.ps1` (which can mount `R:\` and create `tmp/`), validates the toolchain/runtime inventory, reports Git working-tree state, and warns when deployed FFmpeg/mpv binaries are older than the tracked source inputs. `-Release` makes 7-Zip required; `-RequireNvidia` makes the NVIDIA checks required. Freshness is advisory here; `project_preflight.ps1 -Release` blocks packaging when a tracked build input is newer than its artifact. Use `-ReportPath` to write a JSON report.
- `agent/dev.ps1` is the short development workflow entry point. `-Task Doctor` runs the environment diagnostic and repository status; `-Task IterateNvjpeg` performs one incremental decoder build/deploy plus a short FFmpeg/mpv smoke; `-Task QuickNvjpeg` performs the incremental decoder rebuild and a focused regression set; `-Task Changed` maps dirty FFmpeg/mpv files to the affected build and test scope. Add `-IncludeSamples` when the sample corpus is part of the check, and `-NoBuild` when only test selection is wanted. Each workflow writes a transcript under `logs/dev/` unless `-NoTranscript` is supplied.
- `agent/project_preflight.ps1` is the environment gate; it also loads `env.ps1`, which can mount `R:\` and create `tmp/`. Run it before a build. Release preflight also requires the mirror to be on `main` and the FFmpeg decoder DLL/mpv executable to be at least as new as their tracked build inputs, so build first with `build_and_test.ps1 -Target All -BuildOnly`. `-RequireNvidia` is only for hardware-required work. A failed preflight blocks further actions.
- `agent/check_release_decoder.ps1 [-RuntimeDirectory <dir>] [-StageDirectory <dir>]` rejects `NVJ2K_FAULT_INJECTION` / `NVJ2K_FI` markers in decoder sources, patches, runtime DLLs, or a staged package. Exit 0 means no markers were found; exit 1 means a release artifact contains fault-injection instrumentation. `project_preflight.ps1 -Release` and `make_release_zip.ps1` call it automatically.
- `agent/check_release_artifacts.ps1 -Version <version> -MpvPath <mpv.exe> -FfmpegPath <ffmpeg.exe> -FfprobePath <ffprobe.exe> -RuntimeDirectory <dir>` compares mpv/FFmpeg/FFprobe build IDs, mpv's linked FFmpeg ID, and all seven core FFmpeg DLL product versions against the release notes. Release preflight runs it on build/install outputs, and the packager runs it again on the staged binaries.
- `agent/build_and_test.ps1 -Target Nvjpeg|Ffmpeg|Mpv|All` is the unified build entry point. It selects the current short mpv build tree, uses `msys.ps1`, runs the regression suite including the player-only 5-second T30 codec matrix, and verifies samples unless explicitly skipped. Use `-OnlyTests T24,T45,T48` for a focused test selection while iterating. `-BuildOnly` builds the requested target and leaves tests/sample verification to a following workflow step; use this before `prepare_release.ps1` to avoid running release tests twice. Run `agent/prepare_codec_matrix.ps1` separately when fixtures need to be regenerated. Do not use the older standalone shell wrappers when a current Windows build is required.
- `agent/run_all_tests.ps1 -Only T24,T45,T48` keeps the default complete suite unchanged while allowing targeted C, integration, extended, and matrix tests during development. Selectors accept `T24`, `T24,T45`, or a full test script name such as `test_t24_xyz12_colorimetry`. T58 runs only with `-Only T58` or the explicit `-IncludePerformanceComparison` switch; optionally pass `-PerformanceInputPath`, `-PerformanceBaselineVersion`, and `-PerformanceCandidateVersion`.
- `agent/j2k_tools.py` is the standard-library-only JPEG 2000 inspection and fixture helper. Use `info <file> [--json]` to inspect JP2 boxes and codestream markers, `wrap-jp2 <in.j2k> <out.jp2> --enumcs 16|17|18 [--icc <file>]`, `corrupt <in> <out> --mode flip|truncate|zero-header --seed <n> [--at-byte <n>]`, `splice <frame...> --out <dir>`, or `self-test` for GPU-free parser/mutation checks. Parse failures return nonzero; inputs are preserved.
- `agent/make_test_streams.ps1 [-OutputRoot <dir>]` creates deterministic JPEG 2000 fixtures under `samples/jpeg2000/generated/` and writes `manifest.json` with parameters and SHA-256 values. It uses OpenJPEG 2.5.4 and `install/bin/ffmpeg.exe`; it is a manual fixture-preparation step and is not called by the default runner.
- `agent/j2k_compare.ps1 -InputPath <file> [-Frames 24] [-Paths Sysmem,Cuda] [-PsnrMin <dB>] [-Jp2YuvHint auto|container|rgb] [-Report <dir>]` compares native JPEG 2000 with `jpeg2000_nvjpeg`, including metadata, frame hashes, PSNR/error, transfer counters, and exit codes. Markdown, JSON, and raw logs go to `tests/results/j2k_compare/<timestamp>/` unless `-Report` is supplied. Exit 0 means every requested path passed; exit 1 means a comparison failed.
- `agent/build_fault_injection.ps1 -Mode Faults|ThreadIds [-Mutation None|R4|R5|R9|R10]` builds an isolated diagnostic `avcodec-63.dll` under `tests/results/fault_injection/bin/`. It restores the regular source, object, and build DLL after the build. Build this DLL before `agent/run_all_tests.ps1 -Only T61`; never deploy it to `install/bin/` or the portable player.
- `agent/sanitize.ps1 -Mode Sanitizer -Tool memcheck|racecheck|synccheck|initcheck|All [-InputPath <file>] [-Threads 1|4] [-Frames <n>] [-Hw Cuda|None] [-Report <dir>]` runs FFmpeg under NVIDIA Compute Sanitizer and writes raw logs plus Markdown/JSON under `tests/results/sanitizer/`. `-Mode ThreadIds` instead builds the FI diagnostic DLL and checks allocator callback thread IDs against Decode/Destroy. Exit codes are 0 for a clean check, 1 for detected mismatches/errors, 2 when Compute Sanitizer is unavailable, and 3 when the run or report parsing fails. Thread ID agreement is not a substitute for Compute Sanitizer.
- `agent/audit.ps1 -List`, `-Items R1,R3,R6`, or `-All` executes the registered decoder findings and writes `tests/results/audit/latest.md` and `latest.json`, with per-item exit codes and evidence paths. When T61 is selected and the CUDA driver is present, it builds a fresh FI DLL before the test. Inspect the JSON verdicts; a completed audit process does not mean every finding is fixed. Missing requirements are recorded as `SKIPPED` or `NEED-INFO`, never as a pass.
- `powershell -ExecutionPolicy Bypass -File R:\tests\test_t59_abi_vs_sdk.ps1 -VerifyRedGreen` records the SDK enum Red-Green proof: the pre-fix loader from FFmpeg `HEAD` without `TILE_TOO_LARGE`, the current passing working loader, and a mutation that removes `SUCCESS`. It stores isolated loader copies, logs, and JSON under `tests/results/abi_vs_sdk/red_green-<timestamp>/` without changing the active loader.
- `agent/iterate_nvjpeg.ps1` is the shortest decoder feedback loop. It uses `fast_rebuild_nvjpeg.ps1`, deploys only the requested target (`-Target Ffmpeg|Player|Both`), and runs a bounded hidden smoke test. Use `-NoBuild` to test already deployed binaries, `-PlayerGpu` for the D3D11 presentation path, and `-KeepLogs` to preserve the smoke logs.
- `agent/verify_runtime_dlls.ps1` recursively audits PE imports with `objdump.exe` and reports unresolved non-system DLLs before a player or package is launched. Use it against `R:\MPV PLAYER AC-4\mpv.exe` after a build and against a release staging directory before upload.
- `agent/docs.ps1` and `agent/doc_tool.py` are the local documentation entry points. They download official NVIDIA nvJPEG2000 HTML, optionally perform a bounded same-site crawl, convert PDFs into page-marked Markdown/text/JSON, build a compact `index.json`/`chunks.jsonl` search index, and print focused context without opening every source page manually. The wrapper selects the bundled Python runtime when `pypdf`, `pdfplumber`, or `lxml` is needed.
- **Documentation source policy:** use `docs/vendor/nvidia_nvjpeg2k_v0.12/` as the authority for current decoder and encoder behavior, signatures, limits, and implementation decisions. Keep `docs/vendor/nvidia_nvjpeg2k_hidden_v0.8.1/` and `docs/vendor/nvidia_nvjpeg2k_cuda1122_v0.2.0/` separate; they are historical API/ABI references only and must not be merged into the current 0.12 index or used to override it.
- **Documentation refresh commands:**
    ```powershell
    powershell -ExecutionPolicy Bypass -File R:\agent\docs.ps1 `
      -Task Fetch -SetName nvjpeg2k

    powershell -ExecutionPolicy Bypass -File R:\agent\docs.ps1 `
      -Task Fetch -SetName nvjpeg2k_hidden_081

    powershell -ExecutionPolicy Bypass -File R:\agent\docs.ps1 `
      -Task Fetch -SetName nvjpeg2k_archive_020 -Crawl
    ```
    The supported set names are `nvjpeg2k`, `nvjpeg2k_hidden_081`, and
    `nvjpeg2k_archive_020`. Do not use `-Crawl` for `nvjpeg2k_hidden_081`:
    its old pages link into the current documentation root and would pull
    unrelated 0.12 pages into the historical set.
- **Documentation search:** search the current set first, then search a historical set explicitly when investigating compatibility or API evolution:
    ```powershell
    powershell -ExecutionPolicy Bypass -File R:\agent\docs.ps1 `
      -Task Search -InputPath R:\docs\vendor\nvidia_nvjpeg2k_v0.12 `
      -Query "nvjpeg2kDecodeImage" -Limit 5

    powershell -ExecutionPolicy Bypass -File R:\agent\docs.ps1 `
      -Task Search -InputPath R:\docs\vendor\nvidia_nvjpeg2k_hidden_v0.8.1 `
      -Query "nvjpeg2kDecodeImage" -Limit 5
    ```
- The current NVIDIA nvJPEG2000 documentation is published as HTML; the documentation audit did not find a separate official nvJPEG2000 PDF. If a CUDA/vendor PDF is obtained later, use `agent/docs.ps1 -Task ConvertPdf` before indexing it, preserve the page markers, and record its source and version separately from the nvJPEG2000 HTML sets. Consult `docs/vendor/nvidia_nvjpeg2k_catalog.md` before adding another NVIDIA source.
- `agent/git_status_all.ps1` prints branch, dirty-state, upstream divergence, and HEAD for FFmpeg, mpv, and the release mirror. Run it before editing or publishing so unrelated user changes are preserved.
- `agent/prepare_release.ps1 -Version <version>` is the preferred release verification and packaging entry point. Build first with `build_and_test.ps1 -Target All -BuildOnly`; preparation then runs release preflight, the complete regression runner, JPEG 2000 sample verification, packaging, and a DLL audit of the synchronized release payload. `-IncludePerformanceComparison` explicitly adds T58 to this run; T58 remains excluded unless requested. Use `-PerformanceBaselineVersion <version>` and `-PerformanceInputPath <file>` to set its comparison baseline and input. `-SkipTests` and `-SkipSamples` are explicit exceptions and must be reported.
- Release publication is fail-closed. `check_release_sources.ps1` rejects staged, unstaged, untracked, `assume-unchanged` and `skip-worktree` source changes, checks mirror snapshots, and reproduces the full FFmpeg patch chain. `build_provenance.ps1` binds clean FFmpeg/mpv commits to SHA-256 hashes and version strings for every release binary. `check_release_payload.ps1` compares the archive with current build outputs, the portable runtime, Lua and configuration. The preflight, direct packager, mirror commit/push path and GitHub uploader invoke these checks; the uploader also rejects arbitrary tags and overwriting a tag that points to another commit. A release cannot be published while any required source or artifact check fails.
- `agent/sync_release_repo.ps1 -Version <version>` synchronizes the mirror's `GEMINI.md`, release helpers, nvJPEG2000 sources/patch, and release notes, then prints the mirror status. A versioned commit must be made from `main`; versioned pushes go only to `origin/main` and require local `main` to be a fast-forward of the remote. The script refuses to commit when the Git index already contains staged changes. Non-release syncs can still explicitly push the current branch.
- `agent/create_github_release.ps1 -Version <version>` requires a clean release mirror on `main`. For a new tag, it verifies `origin/main` matches the source commit and pins the tag to that commit; an existing remote tag remains the source of truth when resuming that version. It verifies the returned GitHub asset name, byte size, and SHA-256 against the local archive after upload. It is create-only by default; use `-Overwrite` only when replacing an existing release asset is intentional. `-DryRun` checks the local release plan without reading credentials or contacting GitHub.
- The GitHub release mirror includes the release and test helper source scripts, including `env.ps1` and `make_release_zip.ps1`, but is not a self-contained Windows build workspace. Toolchains, media fixtures, and local build trees stay in the project workspace; run build/package commands from `R:\agent`, not from a standalone clone of `mpv-ac4-repo`.
- Do not run the GitHub uploader before the archive name, release notes, test result, and mirror status have been checked. GitHub's generated source archives are sufficient; never upload a separate source ZIP.
- The root `agent/` directory contains only supported entry points. Historical one-off `mpv-portable` and old packaging helpers were removed; do not recreate hardcoded ad-hoc scripts there. Put temporary diagnostics in `tests/results/` or `tmp/` and promote them only when they become repeatable tools.

Recommended release flow:

```powershell
powershell -ExecutionPolicy Bypass -File R:\agent\git_status_all.ps1
powershell -ExecutionPolicy Bypass -File R:\agent\build_and_test.ps1 -Target All -BuildOnly
powershell -ExecutionPolicy Bypass -File R:\agent\prepare_release.ps1 -Version <version>
powershell -ExecutionPolicy Bypass -File R:\agent\sync_release_repo.ps1 -Version <version>
# Review the printed mirror status. Versioned commits and pushes are restricted to main:
powershell -ExecutionPolicy Bypass -File R:\agent\sync_release_repo.ps1 -Version <version> -Commit -Push
powershell -ExecutionPolicy Bypass -File R:\agent\create_github_release.ps1 -Version <version>
```

The release uploader pins a new tag to the exact clean `main` commit that was pushed. Do not publish a versioned release from a feature/release branch; that can leave the tag and the default branch on different source histories and create an unnecessary GitHub “Compare & pull request” banner.

---

## 4. Development & Audit Rules (T01–T69)
When working on decoder tasks and audit items:
**Mandatory defect resolution.** Whenever an audit, test, diagnostic, or implementation task confirms a defect in the project, begin fixing it immediately. Reproduce it with a focused failing regression where practical, implement the correction, rebuild, and verify the regression and affected suites. Continue with the next confirmed defect until the in-scope findings are resolved. If an external dependency or required user input genuinely blocks a fix, document the reproduction, blocker, and remaining work, and continue with independent fixes.

**Focused development tests.** During iterative work run the specific tests and directly affected regressions after each change. Reserve the entire suite and sample corpus for release preparation or broad changes requiring complete verification. T48 accepts optional format names, `--exact`, `--odd`, and `--player` for targeted checks.

1. **Red-Green Testing**:
   - For confirmed defects, unit tests must fail on unpatched code and pass after the fix.
   - GPU-independent unit tests belong in `R:\tests\test_t*.c`. Hardware integration tests may use CUDA, the production FFmpeg DLLs, or staged mpv and must report their hardware requirements.
2. **Resource Safety & Atomicity**:
   - Never free an existing valid buffer/resource before a replacement has been successfully allocated.
   - On allocation failure (OOM or deferred CUDA async error), old buffers and metadata must remain intact.
3. **No Phantom Functions**:
   - Do not invent CUDA Driver or nvJPEG2000 functions/flags. Check exact signatures and enum values in `nvjpeg2k_loader.h`, the installed SDK header, and official CUDA Toolkit documentation. Run T59 after loader/SDK declarations change; missing SDK headers are a skip, not a pass.
4. **Hardware Claims**:
   - Never invent or guess FPS, latency, PCIe bandwidth, or memory numbers without physical hardware benchmarks.
5. **D3D11 Interop Integration**:
   - `tests/test_t25_cuda_d3d11_interop.ps1` is a hardware integration test. It skips cleanly when `nvcuda.dll` is unavailable and otherwise requires the rebuilt `mpv.exe` to complete a hidden 10-second `gpu-next`/D3D11 playback with `jpeg2000_nvjpeg`, `cuda[gbrp12]`, and no DtoH/CPU-pack counters.
6. **Patch Reproducibility**:
   - `tests/test_t27_mpvs_patch_chain.ps1` must apply every published mpv patch to a clean base in release order and reject captured diagnostics or unrelated hunks.
7. **Fault Injection Isolation**:
   - Fault-injection hooks are generated only in a temporary decoder source copy under `NVJ2K_FAULT_INJECTION`; the normal source, patch, runtime DLLs, and portable player must not contain the FI marker. Keep the FI DLL under `tests/results/fault_injection/bin/`. Release preflight and ZIP packaging reject FI-marked artifacts.
8. **Honest Check Results**:
   - Report unavailable hardware, tools, or reference data as `SKIPPED` or `NEED-INFO`, never `PASS`. Print the memory-check mode actually used. T60 can complete parser fuzzing without a memory detector, but its warning does not establish sanitizer coverage; missing Compute Sanitizer returns 2 from `sanitize.ps1`.

---

## 5. Release Notes & Changelogs
- All release notes, changelogs, GitHub release descriptions, and lists of changes MUST ALWAYS be written in English.
- While direct conversation with the user may be in Russian (or the user's language), all release documentation, `release_notes_*.md` files, and GitHub releases must strictly use English.
- **Release Notes Style (established in `v1.7.0` / `MPV-Andromeda`)**:
  - **Title & Header**: GitHub release title `MPV-Andromeda v<version>`; body starts with `## v<version> — <Short Summary Title>`.
  - **Tone**: Concise, factual, technical English; use backticks for code identifiers, flags, DLLs, and patch paths. Never fabricate or estimate benchmark numbers.
  - **Sections**:
    1. `### New Features` / `### Bug Fixes` / `### Improvements` — grouped by component using `#### <Feature / Component>` subheadings with concise bullet points (what changed, runtime/fallback behavior, CLI flags, bundled DLLs).
    2. `#### Performance (<CPU/GPU model>)` or `#### Verification` (when applicable) — Markdown table with measured `before → after` metrics and multipliers (`×`).
    3. `### Patches added to repository` (or `### Patches Updated`) — bullet list in `` - `patches/<file>.patch` — <short description> `` format.
    4. `### Component Versions` — bullet list in `- **<Component>**: <version>` format. **Permanent rule**: always include `mpv`, `FFmpeg`, `nvJPEG2000`, `VVdeC`, `libdav2d`, and `yt-dlp`; **do NOT include `libplacebo`**.

---

## 6. Release Archive Packaging Rules
- The release zip archive attached to GitHub releases MUST follow the dynamic version naming convention:
  `MPV-AC4-nvJPEG2000-Windows-<version>-x64.zip` (e.g., `MPV-AC4-nvJPEG2000-Windows-1.7.0-x64.zip`).
- Inside the ZIP archive, the top-level directory MUST NOT contain the version number; it must ALWAYS be statically named:
  `MPV-AC4-nvJPEG2000-Windows-x64/`
- All player distribution files must be placed inside this `MPV-AC4-nvJPEG2000-Windows-x64/` folder.
- The player distribution must be clean: no unapproved user scripts (`.lua`) or temporary files. The reviewed first-party `scripts/jpeg2000_autotune.lua` is included in the executable-directory `scripts/` folder, which mpv auto-loads.
- Placeholders for user storage MUST be included as empty directories: `fonts/`, `script-opts/`, and `shaders/`. The root `scripts/` directory is retained and contains only the reviewed JPEG 2000 autotuner; `mpv/` contains the portable configuration.
- Inside `mpv/`, empty placeholder files MUST be created: `fonts.conf` and `input.conf`. The generated `mpv.conf` must contain these active settings exactly once:
  ```ini
  vd=jpeg2000_nvjpeg
  hwdec=nvdec,d3d11va
  hwdec-codecs=all
  vo=gpu-next
  gpu-api=d3d11
  gpu-context=d3d11
  nvapi-power=auto
  ```
  `vd=jpeg2000_nvjpeg` selects the custom JPEG 2000 decoder first; mpv retains its regular JPEG 2000 decoder as fallback when the custom decoder is unavailable. `jp2_yuv_hint` controls color interpretation for raw three-component JPEG 2000 streams without explicit JP2 color metadata: `auto` honors explicit metadata and Cinema XYZ classification, defaults ambiguous full-resolution components to RGB, and keeps subsampled components as YUV; `container` uses a recognized container YUV matrix for a known raw YCbCr stream; `rgb` forces RGB when explicit JP2 color metadata is absent. Its mpv spelling is `vd-lavc-o=jp2_yuv_hint=<auto|container|rgb>`. Keep it commented in the global `mpv.conf`: mpv forwards `vd-lavc-o` to every FFmpeg decoder, while `jp2_yuv_hint` is specific to the JPEG 2000 decoder. Set `--vd-lavc-o=jp2_yuv_hint=container` for a known YCbCr stream when the container matrix should guide interpretation; `auto` is already the default.
  `hwdec=nvdec,d3d11va` tries NVIDIA NVDEC first and then D3D11VA; `hwdec-codecs=all` permits mpv to use hardware decoding for every codec supported by the selected backend. `vo=gpu-next`, `gpu-api=d3d11`, and `gpu-context=d3d11` select mpv's GPU renderer with the D3D11 backend and context. `nvapi-power=auto` requests Adaptive power mode for other codecs and Prefer Maximum Performance for JPEG 2000, subject to NVIDIA driver/NVAPI availability; mpv may restart to activate a changed profile.
  The global `mpv.conf` must also include the following commented option reference and description:
  ```ini
  # JPEG 2000 raw 3-component color hint: auto, container, or rgb.
  # vd-lavc-o=jp2_yuv_hint=auto
  ```
  The executable-directory `scripts/` folder is loaded automatically; do not add a second explicit `script=` entry for the bundled autotuner.
- The folder `portable_config/` MUST NOT be created or included; `mpv/` is used instead.
- Check and update `yt-dlp.exe` to the latest available upstream version (`yt-dlp -U`) before packaging. The packager attempts this only if the executable exists and may continue when the update fails; verify the version separately when current upstream is required.
- Temporary build or decoder directories like `DECODIR` must never be included.
- ZIP compression MUST remain standard ZIP/Deflate for Windows Explorer and universal archive compatibility. Build the primary archive with 7-Zip `-tzip -mm=Deflate -mx=9 -mfb=258 -mpass=15`; never use LZMA, Deflate64, Zstandard, UPX, or executable repacking.
- If installed, try ECT (`ect -9 -zip`) and AdvanceCOMP (`advzip -z -4 -i 50`) on copies. Validate every candidate with `7z t`, compare entry names with the primary archive, and keep the smallest valid candidate. Report candidate sizes and savings in the packaging log.
- Do not add `.git`, temporary files, logs, caches, debug symbols, or archives already inside the player distribution unless they are required runtime assets. Do not create nested source archives.
- Package Windows x64 archives via: `powershell -ExecutionPolicy Bypass -File R:\agent\make_release_zip.ps1 -Version <version>` (`-Version` is mandatory; archives go into the shared `R:\release_assets\` directory and retain their version in the ZIP filename). It requires `mpv-build-cuda-short\mpv.exe` and every listed core FFmpeg DLL from `install\bin\`; it never falls back to an older portable `mpv.exe` or older core DLLs. Same-name current DLLs from `install\bin\` replace portable copies; the required MinGW runtime list must exist in UCRT64, and transitive imports resolve from the current FFmpeg install or UCRT64. It validates mpv/FFmpeg/FFprobe build IDs and FFmpeg DLL product versions against the release notes, then requires the ZIP entry list and every staged-file SHA-256 to match the final payload. The previous ZIP remains available until the replacement passes validation. It uses `R:\MPV PLAYER AC-4` for base assets and synchronizes that folder only after the archive passes validation, restoring the previous folder if that sync fails. Do **not** build or upload a separate `MPV-AC4-nvJPEG2000-Source-*.zip` asset (GitHub auto-generates source archives from the release tag).
- `.gitattributes` fixes project text line endings (LF for source, docs, patches, and PowerShell; CRLF for `.bat`) so Windows Git autocrlf messages and line-ending churn do not obscure release diffs.

---

## 7. Project Structure & Directory Layout
- `src/` — Source trees for FFmpeg, mpv, dav2d, and VVdeC. Active FFmpeg decoder and loader files are under `src/ffmpeg-upstream/libavcodec/`; release snapshots are under `mpv-ac4-repo/src/`.
- `tests/` — Automated unit tests, mock suites, and decoder audit tests (`test_t01_comprehensive.c`–`test_t24_xyz12_colorimetry.c`; `test_t07_sticky.c` includes SIZ subsampling parser tests `7-16`/`7-17`; `test_t12_pixfmt.c` includes e2e `jpeg2000_nvjpeg` `YA8` SW fallback test `12-15` against `avcodec-63.dll`; `test_t16_mem_cleanup.c` verifies GPU/pinned buffer release on `use_hw` and sticky fallback; `test_t17_cuda_stream.c` verifies non-blocking `CUstream` lifecycle and fallback; `test_t18_hw_pool_size.c` verifies `initial_pool_size` calculation with `extra_hw_frames` and `hw_pool_size`; `test_t19_sw_fallback_threads.c` verifies `FF_THREAD_SLICE` multi-threaded SW fallback sync decode; `test_t20_get_format_cache.c` verifies `ff_get_format()` negotiation caching and invalidation; `test_t21_hw_formats.c` verifies exact-precision CUDA zero-copy format selection; `test_t22_stream_parse_mode.c` verifies JP2 vs raw J2K `StreamParse` `save_metadata` dispatch; `test_t23_simd_pack.c` verifies scalar/SSE2/AVX2 plane and `XYZ12LE` packing against an independent scalar reference; `test_t24_xyz12_colorimetry.c` verifies DCP `XYZ12LE` metadata on both the GPU/system-memory path and software fallback path).
  - `tests/test_t14_zero_copy.ps1` — hardware integration test for the deployed FFmpeg CUDA path; confirms the supplied CUDA context, CUDA hardware frames, `GBRP12LE`, and byte-exact plane parity against system-memory output.
  - `tests/test_t15_differential.ps1` — differential and edge-case test suite comparing `jpeg2000_nvjpeg` against native `jpeg2000` (synthetic lossless parity via `opj_compress`, sample PSNR with `setparams`, and truncated/corrupt bitstream resilience).
  - `tests/test_t25_cuda_d3d11_interop.ps1` — hidden NVIDIA integration test for the native CUDA–D3D11 path; stages the rebuilt executable with the portable DLL set, saves `tests/results/cuda_d3d11_interop/latest.log`, and rejects DtoH/CPU-pack fallback or missing runtime evidence.
  - `tests/test_t26_d3d11va_fallback.ps1` — validates the ordered `nvdec,d3d11va` profile and a vendor-neutral D3D11VA H.264 playback path.
  - `tests/test_t27_mpvs_patch_chain.ps1` — applies all published mpv patches to a clean source worktree in release order and checks patch hygiene.
  - `tests/test_t28_decoder_audit.c` — GPU-free regression tests for NLT marker positions, complete per-component sticky signatures, and explicit `AV_PIX_FMT_NONE` negotiation rejection.
  - `tests/test_t29_nonwindows_options.ps1` — verifies that the non-Windows decoder context matches the shared option table.
  - `tests/test_t31_cuda_d3d11_audit.ps1` — source-level CUDA–D3D11 ownership, mapped-error, shared-resource, and init-cleanup contract checks.
  - `tests/test_t32_cuda_d3d11_lifecycle.ps1` — staged CUDA–D3D11 lifecycle, frame-pool, and format-sequence smoke test; not a long-soak leak proof.
  - `tests/test_t33_cuda_d3d11_pixel_parity.ps1` — first-frame D3D11 CUDA-versus-software screenshot pixel comparison with a 1-LSB tolerance.
  - `tests/test_t34_hw_frames_reuse.c` — production CUDA decoder frame-pool reference reuse after flush and format renegotiation.
  - `tests/test_t36_transitions.c`, `test_t37_format_sequence.c`, `test_t40_metadata.c`, and `test_t44_flush_seek.c` — production FFmpeg API tests for CUDA/YA8 fallback transitions, reused versus fresh decoder across formats, JP2 color metadata, and repeated seek/flush. Shared helpers are in `tests/jpeg2000_api_helpers.h`.
  - `tests/jpeg2000_extended.py` — T35 six-frame pixel parity across all nine zero-copy formats, T38 CUDA soak with process memory sampling, T39 concurrent decoder processes, T41 exact 8–16-bit grayscale samples, T42 odd-sized alpha formats, and T43 measured throughput/frame output intervals. Run it using `R:\msys64\ucrt64\bin\python.exe`; direct invocation supports the physical project path when `R:` is unavailable. T38 and T43 save JSON reports in `tests/results/jpeg2000_extended/`.
  - T40 covers sRGB/sYCC and metadata isolation for existing ICC header-only fixtures. T45 verifies complete ICC profile preservation and next-frame isolation. T38 reports per-process VRAM when NVIDIA telemetry supplies it. T43 includes hashing and GPU download overhead.
  - `tests/test_t45_icc_profile.c` — requires byte-exact preservation of a complete Windows sRGB ICC profile in JP2 and checks isolation from the following raw J2K frame. The initially failing regression passes after the ICC side-data fix and runs by default.
  - `tests/test_t46_vram_soak.ps1` — PID-specific WDDM dedicated VRAM monitoring, CUDA playback and transfer evidence, and a bounded post-warmup memory range. The default duration is 300 seconds. The 120-second verification passed at 173.195 MiB throughout the sampled steady state. Reports are in `tests/results/jpeg2000_extended/t46.json` and its associated logs.
  - `agent/prepare_codec_matrix.ps1` — one-time preparation of the 5-second JPEG2000, VVC and AV2 player fixtures; not called by general tests.
  - `tests/test_t30_codec_matrix.ps1` — player-only playback test for the prepared JPEG2000, VVC and AV2 fixtures with decoder-selection and successful-completion evidence.
  - `tests/test_t59_abi_vs_sdk.ps1` / `agent/test_t59_abi_vs_sdk.py` — default GPU-independent comparison of loader enums, x64 layouts, and function declarations against nvJPEG2000 SDK 0.12. `-VerifyRedGreen` checks FFmpeg `HEAD`'s pre-fix `TILE_TOO_LARGE` failure, the current passing loader, and a removed-enum mutation; evidence is written to `tests/results/abi_vs_sdk/`.
  - `tests/test_t60_parser_fuzz.ps1` / `agent/parser_fuzz.py` — default parser-marker extraction, harness checks, and 200,000 deterministic mutations. It reports whether ASan/UBSan/PageHeap is active and warns when no memory detector is available.
  - `tests/test_t61_fault_injection.ps1` and `tests/t61_flush_recovery_helper.c` — targeted NVIDIA integration checks for R4, R5, R9, and R10, including allocation-failure recovery after flush; requires the separate FI DLL.
  - `tests/test_t69_pinned_frame_pool.c` — default GPU-free unit test for `NVJPEG2KPinnedFramePool` (added in v3.1.5): covers 64 KiB rounding, exact pointer reuse, 32-slot and 256 MiB byte caps, best-fit selection, `closed=1` teardown with outlived frames, `retain_on_error=1` leak safety, 8-thread concurrent alloc/release stress, primary CUDA context retain/release, and single `FreeLibrary()` on final unref.
  - `tests/test_t70_audit_defects.c` — default GPU-free regression test for the 2026-12-25 JPEG 2000 audit findings (`A1`, `A2a`, `A2b`, `A4`, `A7`, `A8`, `A11`, `A12`) plus `nvjpeg2k_copy_plane_nt` byte-parity checks across odd widths and unaligned offsets.
  - `tests/test_t71_cuda_d3d11_defects.c` and `tests/test_t71_cuda_d3d11_defects.ps1` — default CPU-only injected-fault regression suite validating production `prepare_xyz12_to_rgba64`, `mapper_map`, and `cuda_d3d11_init` checks (`C1a/C1b` missing `cuLaunchKernel` and dimension/overflow validation, `C2a–C2c` XYZ12 source stride checks, `C3a–C3d` required graphics interop symbols).
  - `tests/test_cuda_d3d11_faults.ps1` and `tests/test_cuda_d3d11_faults.c` — standalone injected-fault regression suite (9 scenarios) for the production `hwdec_cuda_d3d11.c` mapper. Run from the project root (`R:\tests\test_cuda_d3d11_faults.ps1`).
  - `tests/test_environment_guards.ps1` — standalone regression tests for `agent/env.ps1` physical-root and `R:` mount guards. Run from the project root.
  - `tests/test_msys_stage_concurrency.ps1` and `tests/test_msys_stage_stub.c` — standalone concurrent runtime-DLL staging test for `agent/msys.ps1` using a compiled stub `bash.exe`. Run from the project root.
  - `tests/test_release_stage_imports.ps1` — standalone PE import enumeration check for `agent/make_release_zip.ps1`. Run from the project root.
  - `tests/test_jpeg2000_autotune.lua` — standalone LuaJIT focused regression test for `scripts/jpeg2000_autotune.lua`. Run with `R:\msys64\ucrt64\bin\luajit.exe R:\tests\test_jpeg2000_autotune.lua "R:\MPV PLAYER AC-4\scripts\jpeg2000_autotune.lua"`.
- `samples/` — Test media files:
  - `samples/jpeg2000/generated/` — reproducible tool-generated diagnostic fixtures and `manifest.json`; regenerate with `agent/make_test_streams.ps1`.
  - `samples/jpeg2000/` — J2K/JP2 box test files (`sample_colr_*.jp2`, `sample_nlt*.jp2`, `seq_*.j2k`), video streams (`test_*.mkv`), and `zc_10s/` (9 10-second zero-copy format verification streams).
  - `samples/ac4/` — Dolby AC-4 / Atmos audio streams and test videos (`.mp4`, `.ts`, `.wav`).
  - `samples/av2/` — AV2 test streams (`avm_bus_352x288.ivf`, `test_av2_10s.ivf`, `test_av2_10s.mkv`, `test_av2_10s.mp4`).
  - `samples/codec_matrix/` — prebuilt 5-second JPEG2000, VVC and AV2 player fixtures plus `manifest.json`; regenerate only with `agent/prepare_codec_matrix.ps1`.
- `agent/` — Automation scripts, developer tools, and packaging scripts:
  - `agent/doctor.ps1` — Read-only development environment health check with optional release/NVIDIA requirements and JSON output.
  - `agent/dev.ps1` — Short developer workflow for status, diagnostics, focused nvJPEG2000 iteration, and changed-file build/test routing; transcripts go to `logs/dev/`.
  - `agent/iterate_nvjpeg.ps1` — One-build/one-smoke decoder feedback loop for FFmpeg and/or the portable player.
  - `agent/run_all_tests.ps1` — Runs the numbered suite across `tests/` (T01–T68, with gaps where tests do not exist), including automated compilation, production FFmpeg API tests, D3D11 pixel parity, the codec matrix, and default T59/T60 and T62–T68. T54, T57, T58, and T61 are targeted; T32, T38, T43, and T46 are explicit opt-ins.
  - `agent/j2k_tools.py`, `agent/make_test_streams.ps1`, and `agent/j2k_compare.ps1` — JPEG 2000 inspection, deterministic fixture preparation, and native-versus-nvJPEG2000 comparison.
  - `agent/build_fault_injection.ps1` and `agent/fault_injection_overlay.py` — Isolated FI DLL build and temporary source instrumentation.
  - `agent/sanitize.ps1` and `agent/audit.ps1` — CUDA/allocator diagnostics and the executable R1–R10/N1 findings registry.
  - `tests/test_t58_performance_ab.ps1` — Explicitly compares a baseline release ZIP with the candidate portable runtime and writes a Markdown summary plus raw measurements; it runs only through `-Only T58`, `-IncludePerformanceComparison`, or a direct invocation.
  - `agent/benchmark_nvjpeg2k_pack.ps1` — Runs the scalar-control versus SIMD decoder A/B benchmark and records wall time, FPS, and FFmpeg timing.
  - `agent/fast_rebuild_nvjpeg.ps1` — Incremental rebuild of `nvjpeg2kdec.o` and `avcodec-63.dll` with selectable deploy target (`Install`, `Player`, or `Both`); `-ForceRecompile` handles restored source timestamps.
  - `agent/test_samples_nvjpeg.ps1` — Automated batch verification of all media samples in `samples/jpeg2000/`.
  - `agent/update_nvjpeg_patch.ps1` — Synchronizes `src/` and updates the standalone patch file.
  - `agent/make_release_zip.ps1` — Builds clean Windows x64 release archive and synchronizes `MPV PLAYER AC-4/` (attempts to update an existing `yt-dlp.exe`).
  - `agent/project_preflight.ps1` — Environment gate for the mounted drive, runtime DLL inventory, tools, repositories, and release prerequisites.
  - `agent/check_release_decoder.ps1` — Release guard for fault-injection markers in decoder source, patches, runtime DLLs, and staged packages.
  - `agent/check_release_artifacts.ps1` — Checks mpv/FFmpeg build IDs and core FFmpeg DLL versions against the release notes.
  - `agent/build_and_test.ps1` — Unified current-target build, runtime audit, regression tests, and sample verification entry point.
  - `agent/verify_runtime_dlls.ps1` — Recursive PE import audit for the player and release staging directories.
  - `agent/docs.ps1` / `agent/doc_tool.py` — Vendor documentation fetch, HTML/PDF normalization, chunk indexing, and fast search.
  - `agent/git_status_all.ps1` — Read-only status report for FFmpeg, mpv, and the release mirror.
  - `agent/prepare_release.ps1` — Runs the complete release verification and packaging sequence for a version.
  - `agent/sync_release_repo.ps1` — Synchronizes release metadata/tooling and optionally commits/pushes the mirror with explicit switches.
  - `agent/create_github_release.ps1` — Version-aware GitHub release and ZIP uploader with dry-run and safe overwrite modes.
  - `agent/msys.ps1` — Runner for commands inside the MSYS2 UCRT64 toolchain environment.
- `MPV PLAYER AC-4/` — Ready-to-run portable distribution of mpv with nvJPEG2000, AC-4, VVdeC, and AV2 (`libdav2d`).
- `mpv-ac4-repo/` — Local clone of the GitHub source/release mirror (`origin main`); it contains project helper scripts and test source snapshots, while toolchains, media fixtures, source trees and build/install artifacts remain in the workspace.
- `patches/` — Standalone patch files for FFmpeg and mpv.
- `tests/audit/findings.json` — Current audit registry; `tests/results/audit/` contains the latest Markdown/JSON report and run evidence.
- `tests/results/j2k_compare/`, `tests/results/fault_injection/`, `tests/results/sanitizer/`, and `tests/results/parser_fuzz/` — Comparator, isolated FI DLL/T61, sanitizer, and T60 outputs.
- `releases_archive/` — Historical release archives and zip packages (keep root `R:\` free of old `.zip` files).
- `release_assets/` — shared local directory containing the versioned Windows x64 release archives.
- `logs/` — Test, build, and profiling logs (including `logs/nsys_20261206/` for Nsight Systems captures; keep profiling dumps out of root `R:\`).
- `tmp/`, `cache/`, `home/`, `downloads/` — Sandbox-local temp (`TEMP`/`TMP`), cache (`XDG_CACHE_HOME`), MSYS/git home (`HOME`), and downloaded source tarballs configured by `agent/env.ps1`. Keep `tmp/` directory present (empty when idle).
- `docs/` — Release notes (`docs/releases/`), decoder audit reports (`docs/jpeg2000_decoder_audit_followup_2026-12-06.md`, `docs/jpeg2000_decoder_error_fix_plan_2026-12-07.md`), full test audit and extended results (`docs/jpeg2000_test_audit_2026-12-07.md`), optimization roadmap (`docs/jpeg2000_optimization_roadmap.md`), rejected v3.1.3 experiments (`docs/jpeg2000_rejected_experiments_2026-12-20.md`), 3.1.2/3.1.3 review verification (`docs/review_3.1.2_3.1.3_results_2026-12-25.md`), the NVIDIA documentation map (`docs/vendor/nvidia_nvjpeg2k_catalog.md`), and the generated vendor-documentation workspaces (`docs/vendor/nvidia_nvjpeg2k_v0.12/` for current behavior, `docs/vendor/nvidia_nvjpeg2k_hidden_v0.8.1/` and `docs/vendor/nvidia_nvjpeg2k_cuda1122_v0.2.0/` for historical API/ABI comparison).
- `install/` — Built FFmpeg prefix binaries and libraries.
- `mpv-build/` — older mpv build tree retained for reference.
- `mpv-build-cuda-short/` — current active full mpv build directory; the
  short path avoids `windres` failures caused by spaces in the source path.
- `tests/results/nvjpeg2k_gpu_power/mpv-1.9.2-candidate/` — isolated runtime for NVAPI/player drop tests. Destructive or first-launch NVAPI profile tests must use an isolated copy in a random directory rather than `MPV PLAYER AC-4/`.

---

## 8. NVAPI Power Profile & Playback Testing Notes
- **Default Power/Playback Test Sample**: Use `R:\samples\jpeg2000\test_12bit_1min_144mbps.mkv` (`1998×1080`, `gbrp12le`, 24 fps, ~157 Mbps) for standard GPU power-mode and playback drop tests. The dedicated 4K `test_4k_30s.mkv` benchmark on RTX 4070 SUPER measured approximately 16.8 FPS with both output paths. See `docs/jpeg2000_gbrp_4k_zero_copy_2026-12-07.md` for the results.
- **NVAPI DRS ownership**: FFmpeg's `nvjpeg2kdec.c` default is `nvapi_pstate=-1`, so standalone FFmpeg does not change a persistent profile. mpv owns a separate profile through `--nvapi-power=off|auto|max`. On a normal `auto` startup it requests mode 0 (*Adaptive*) before GPU/window initialization; JPEG 2000 requests mode 1 (*Prefer maximum performance*), while other codecs request Adaptive. A process restarted to activate JPEG 2000 retains its requested mode at startup. Mode changes during playback can still trigger a restart; the restart is guarded by `MPV_NVAPI_RESTARTED_MODE`. The profile is associated with the normalized executable path, and NVIDIA/NVAPI availability and successful profile updates determine whether the request takes effect.
- **First-launch isolation**: For a fresh NVAPI profile test, copy the runtime to a random directory and rename the executable too (a random folder alone is insufficient).
- **Hidden Player & Decoder Tests**:
  - Always run test binaries hidden via PowerShell `Start-Process -WindowStyle Hidden -PassThru`; never rely on a visible mpv window.
  - Set `PATH` to include `R:\install\bin`, `R:\mpv-build-cuda-short`, and `R:\msys64\ucrt64\bin` before running locally built binaries (missing MinGW DLLs cause `0xC0000135`).
  - Decoder/NVAPI check: `--vo=null --end=10 --keep-open=no --idle=no`.
  - Real presentation drop check (`--vo=null` cannot prove presentation drops): `--vo=gpu-next --gpu-api=d3d11 --window-minimized=yes --osc=no --end=10 --keep-open=no --idle=no`, capturing `frame-drop-count` and `decoder-frame-drop-count` via `--term-status-msg` or a Lua timer (`mpv --log-file` does not log status-line drop counts; `PresentMon_x64.exe` requires Admin or `Performance Log Users` for ETW).
  - Decoder-only A/B benchmark commands (compare identical frame counts, report medians/spread, and note that `nvidia-smi dmon -s t` PCIe telemetry is device-wide, not per-process):
    - System-memory: `ffmpeg.exe -hide_banner -loglevel error -nostats -c:v jpeg2000_nvjpeg -i R:\samples\jpeg2000\test_12bit_1min_144mbps.mkv -frames:v 240 -an -f null -`
    - CUDA zero-copy: add `-hwaccel cuda -hwaccel_output_format cuda` before `-c:v`.
- **Incremental Rebuild Timestamp Gotcha**: When replacing `nvjpeg2kdec.c` with a file that has an older `LastWriteTime` than `nvjpeg2kdec.o`, update its timestamp (`touch`) before running `fast_rebuild_nvjpeg.ps1` so `make` recompiles `nvjpeg2kdec.o`.

## 9. Zero-Copy Architecture Notes
- Zero-copy JPEG 2000 output is implemented in `src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c`: accepts FFmpeg/mpv's CUDA device context and writes exact-precision planar frames (`YUV420P`, `YUVA420P`, `YUV422P`, `YUV444P`, `YUV420P10LE`, `YUV422P10LE`, `YUV444P10LE`, `GBRP`, `GBRP12LE`, `YUV444P16LE`) and packed grayscale-alpha frames (`YA8`, `YA16LE`) directly into a CUDA `AVHWFramesContext` using a dedicated `CU_STREAM_NON_BLOCKING` stream. The automatic initial pool size is `2 + extra_hw_frames`, or `thread_count + 1 + extra_hw_frames` with frame threading. If CUDA hardware frames are unavailable, output uses DtoH plus CPU packing.
- `GBRP` (exact 8-bit precision) and `GBRP12LE` are registered in `libavutil/hwcontext_cuda.c`, and mpv's `vd_lavc` allows `jpeg2000` with `AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX`. T47 proves six-frame 4K GBRP hardware/system-memory hash parity and zero decoder transfers in the CUDA instance.
- The expanded CUDA frame path registers planar RGB/RGBA, grayscale, YUV 4:2:0/4:2:2/4:4:4, YUVA, and packed YA containers. A lazily loaded CUDA PTX kernel aligns intermediate sample precisions and interleaves nvJPEG2000's separate luminance/alpha planes directly into `YA8` or `YA16LE` CUDA frames. T48 checks CPU/CUDA pixel hashes; its YA cases cover odd dimensions, precisions 1–8 and 9–16, zero decoder transfers, and actual mpv D3D11 presentation. On nvJPEG2000 0.12, 4:4:0 test streams are rejected by the SDK. `xyz12le` stays in CUDA memory and mpv's CUDA mapper converts it to renderer-supported `rgba64` with a GPU kernel; keep the DCP XYZ color metadata. This rendering path requires the rebuilt mpv executable as well as the current FFmpeg DLLs. T48 and `tests/results/jpeg2000_xyz12_zero_copy_20261212/player-target-after-sync.log` cover the format and real D3D11 playback; `test_xyz12_pixel_parity.ps1` compares the rendered DCP frame at 10 seconds with the software reference (max pixel delta 1 LSB). Current verified formats and limitations: `docs/jpeg2000_cuda_format_matrix_2026-12-13.md`.
- Decoder-owned `dtoh_calls` / `pack_calls` counters verify zero-copy (a successful zero-copy run must report zero decoder DtoH/CPU-pack work).
- **Raw JPEG 2000 color hints:** `jpeg2000_nvjpeg` accepts `-jp2_yuv_hint auto|container|rgb`. Explicit JP2 sRGB/sYCC metadata and Cinema XYZ classification take priority. For three full-resolution components without explicit JP2 color metadata, `auto` now defaults to RGB like FFmpeg's native decoder, even when a container matrix is present; subsampled components still select a YUV format. This changes the old default for ambiguous full-resolution YCbCr codestreams. For a known YCbCr stream, use `-jp2_yuv_hint container` with FFmpeg or `--vd-lavc-o=jp2_yuv_hint=container` with mpv; this uses a recognized container YUV matrix even when MCT is present. `rgb` forces RGB when explicit JP2 color metadata is absent. Four-component `auto` retains the earlier container/MCT heuristic.
- **Sample precision and JP2 SAR:** Full-range grayscale and RGB samples, plus alpha, are normalized with integer rounding when source precision is smaller than the output format depth; limited-range gray/RGB and YUV color channels retain code-value alignment. Unambiguous unsigned packed gray, gray/alpha and RGB software fallback receives the same normalization. JP2 resolution ratios reduce before applying their signed decimal exponents. T62 checks ambiguous RGB defaults, T63 checks resolution exponents, T64 verifies grayscale values for source depths 1–16 on both output paths and software fallback, including limited-range controls, T65 checks explicit YCbCr component preservation, and T66 checks RGB, gray/alpha, YUVA and packed RGB/alpha fallback values. These tests run by default and can be selected with `-Only T62,T63,T64,T65,T66`.
- **CUDA frame allocation failure:** if `av_hwframe_get_buffer()` fails, the decoder clears the unusable CUDA frame references and continues the current frame with system-memory output. Frame-thread workers share this choice until `flush`, which permits CUDA output to be negotiated again. The decode still uses nvJPEG2000; system-memory output uses the existing device scratch buffers and DtoH path. `sw_fallback()` also copies `err_recognition` and `skip_frame` to its native decoder.
- **Decoder audit follow-up for 2.9.0:** the complete R3 color-hint matrix is under `tests/results/j2k_compare/R3-matrix-20261219/`. It covers four RGB/YCbCr MCT=0 fixtures with `auto`, `container`, and `rgb`, comparing system-memory and CUDA outputs to native FFmpeg. Eight of twelve configurations passed normalized sample comparison; four BT.709-tagged `auto`/`container` cases selected YUV while native FFmpeg selected RGB. The explicit `rgb` hint matched native output on those fixtures. The existing `sample_colr_*.jp2` controls retained their expected GBRP/sYCC YUV formats, and T40 passed. This documents the remaining color-intent ambiguity when the codestream and container metadata disagree.
- **Decoder audit status (2026-12-19):** the full follow-up report is `docs/jpeg2000_decoder_audit_2.9.0_2026-12-19.md`. T61's latest run passed R4 status-9 recovery, R5 five injected CUDA allocation failures plus flush recovery, R9 close cleanup retry, R10 status-10 parse/decode, and unknown status 11 parse/decode. The R5 red run output 5/10 frames; the final run output 120/120. T59 matches SDK 0.12 enums, x64 layouts, and function signatures; the ABI Red-Green report is `tests/results/abi_vs_sdk/red_green-20261219T113107Z/report.json`. Latest T61 evidence is `tests/results/fault_injection/T61-20261219-144436/report.json`. R6 had zero thread ID mismatches across four 500-frame routes, but Compute Sanitizer is unavailable; memory/race checks remain `NEED-INFO`. T54 and T57 passed separately after the full run. N1 remains `SKIPPED` until a trusted non-type-3 Part-2 reference stream is available.
- Hardware-frame pool reuse must restore `avctx->hw_frames_ctx` after `ff_get_format()` clears it. The decoder uses `av_buffer_replace()` and publishes replacement pools only after reference allocation succeeds. T34 and T44 cover this contract.
- Apply DCP XYZ colorimetry directly to the output frame on both decoder paths so subsequent RGB frames keep independent metadata. T24 covers DCP-to-RGB transitions.
- Preserve complete embedded JP2 ICC profiles in `AV_FRAME_DATA_ICC_PROFILE` on decoded frames, including native software fallback and JP2 headers with multiple `colr` boxes (enumerated followed by restricted ICC). T45 and T55 validate exact profile bytes and next-frame isolation.
- Treat 2-component `YA8`/`YA16LE` frames with monochrome/gray colorimetry (`AVCOL_RANGE_JPEG` default, `AVCOL_SPC_UNSPECIFIED`, `AVCOL_TRC_IEC61966_2_1` for `NVJPEG2K_COLORSPACE_GRAY`) on both CUDA and system-memory paths, unref stale `avctx->hw_frames_ctx` on `sw_fallback()` or non-CUDA `ff_get_format()` selection, zero-initialize unused `nvjpeg2kImage_t` entries, and share sticky fallback state and the permanent CUDA-unusable gate across frame-thread contexts (`T55`, `T56`).
- **JPEG 2000 optimization research (2026-12-14):** use `docs/jpeg2000_optimization_research_2026-12-14.md` as the consolidated evidence and experiment record. The report-named local sample is GBRP12; use the M: DCP fixture for XYZ12 findings. Interleaved nvJPEG2000 output had no repeatable decode-time gain; `pack_xyz12` is a small share of frame time; per-frame host registration was about 2.6× the CPU copy cost and replacing FFmpeg buffers would violate the no-DR1 rule; the DCP has one tile; four FFmpeg workers already keep the GPU busy. The two-slot pipeline trial measured +16.37% only for one-thread system-memory decode, with about 85 MiB extra process peak RSS and one frame of latency. It was rejected and removed from the active decoder; treat it as a completed experiment, not a supported option or part of the 2.9.0 patch.
- On system-memory output (`!use_hw && !sysmem_zc_xyz12`), call `ff_thread_finish_setup()` before `nvjpeg2kDecode()`, then call `ff_get_buffer()` after launching asynchronous GPU decode so CPU frame allocation overlaps with GPU decoding (`FF_THREAD_FRAME` workers also overlap). On `sysmem_single_sync = !use_hw`, decode and DtoH run on the per-worker `CUstream` with one final sync and without `dtoh_mutex` serialization. Keep inheritable `AVCodecContext` fields stable after setup; publish late software-fallback output fields to the user context after its worker completes. T57 checks measured decode-interval overlap for system-memory and CUDA output paths. Also release `sysmem_packed_dev`/`sysmem_packed_host` via `free_sysmem_packed()` when switching away from system-memory `XYZ12LE`, call `av_frame_unref(frame)` on `ret < 0 && !fallback`, and keep `NVJPEG2K_ALLOC_CACHE_SLOTS` at `64` with overflow-safe size matching (`T56`).
- Do not add `AV_CODEC_CAP_DR1` back: direct `AVHWFramesContext` allocation is intentional.
- The native mpv D3D11 interop backend (`src/mpv/video/out/hwdec/hwdec_cuda_d3d11.c`) registers shared D3D11 textures with `cuGraphicsD3D11RegisterResource`, maps each resource for the individual CUDA copy, unmaps it before D3D11 sampling, and uses full CUDA stream synchronization. It is bound to the D3D11 display GPU; an incompatible explicit `--cuda-decode-device` is rejected instead of being ignored. The release profile uses `--gpu-api=d3d11` with `--hwdec=nvdec,d3d11va`: NVIDIA uses CUDA/NVDEC first, while AMD or a CUDA initialization failure falls through to D3D11VA. A stale portable `mpv.exe` can decode `cuda[xyz12]` but still fail rendering with `Unsupported format: xyz12`; sync the rebuilt executable from `mpv-build-cuda-short`.

## 10. Tool Paths
- `ffmpeg.exe`: `R:\install\bin\ffmpeg.exe`
- OpenJPEG `opj_compress` 2.5.4: `R:\msys64\ucrt64\bin\opj_compress.exe`
- NVIDIA Compute Sanitizer: not installed or available on `PATH` in the latest audit environment. `agent/sanitize.ps1 -Mode Sanitizer` reports exit code 2 when it cannot find the toolkit component.
- `mpv.exe`: `R:\mpv-build-cuda-short\mpv.exe` (or `R:\tests\results\nvjpeg2k_gpu_power\mpv-1.9.2-candidate\mpv-j2k-candidate.exe` for isolated candidate tests)
- Nsight Systems (`2025.4.1.0`): `C:\Program Files\NVIDIA Corporation\Nsight Compute 2025.4.1\host\target-windows-x64\nsys.exe`
- PresentMon (`1.9.12728.0`): `C:\Program Files\NVIDIA Corporation\FrameViewSDK\bin\PresentMon_x64.exe`

## 11. Release Archive Configuration and DLL Policy
- The clean archive config is generated inline by `agent/make_release_zip.ps1`; `R:\MPV PLAYER AC-4` is automatically synchronized with that clean payload whenever `make_release_zip.ps1` runs.
- Archive `mpv/mpv.conf` must contain the active settings `vd=jpeg2000_nvjpeg`, `hwdec=nvdec,d3d11va`, `hwdec-codecs=all`, `vo=gpu-next`, `gpu-api=d3d11`, `gpu-context=d3d11`, and `nvapi-power=auto` (compiled mpv default without a config remains `off`). It must also document `vd-lavc-o=jp2_yuv_hint=auto` as a commented option; keep it commented because mpv forwards `vd-lavc-o` to every FFmpeg decoder. `jp2_yuv_hint` values are `auto` (the decoder default), `container` (use a recognized container YUV matrix for ambiguous raw YCbCr), and `rgb` (force RGB in the absence of explicit JP2 color metadata). mpv automatically loads the reviewed `scripts/jpeg2000_autotune.lua` from the executable-directory `scripts/` folder; adding an explicit `script=` entry would load it twice. mpv's normal decoder list keeps the regular `jpeg2000` decoder as the fallback when nvJPEG2000 is unavailable.
- Required MinGW/runtime DLLs (`libgcc_s_seh-1.dll`, `libstdc++-6.dll`, `libwinpthread-1.dll`, `libz-1.dll`, etc., resolved by `objdump.exe` in `make_release_zip.ps1`) must stay bundled for clean Windows machines.
- Packaging validation must verify: only the reviewed `scripts/jpeg2000_autotune.lua` is present, `libvvdec.dll` is present, empty config placeholders are preserved, required `mpv.conf` keys are present, and every imported MinGW/FFmpeg/runtime DLL is present in the staged archive. A missing import such as `libiconv-3.dll` must fail packaging rather than be masked by copying the incompatible `libiconv-2.dll`.
- The bundled autotuner normally saves its cache as `MPV PLAYER AC-4/mpv/jpeg2000-thread-cache.json`, derived from the location of `scripts/jpeg2000_autotune.lua` independently of the active mpv config directory and working directory. When the script location cannot be resolved it falls back to the executable directory and then the working directory. Cache creation also depends on the tuning outcome and a successful filesystem write. The cache is excluded from release archives.
- Autotuner portability: `ffmpeg.exe` and `ffprobe.exe` must be resolved beside the portable player; if missing, tuning stops instead of using another copy from PATH. `nvidia-smi.exe` is optional telemetry, searched beside the player, in NVIDIA's standard `Program Files/NVIDIA Corporation/NVSMI` folder, then PATH. Without it only GPU telemetry is unavailable; hardware decoding still requires a compatible NVIDIA driver on the host.
- Autotuner OSD: F1 toggles the report; it stays visible after completion and file end until F1 is pressed or another file starts. It shows approximate probe progress, thread/FPS results, selected `hwdec-threads`, separate FFmpeg probe-transfer counters and live CUDA renderer status, NVAPI DRS power-profile readback, and NVIDIA load, power, temperature, and VRAM telemetry. The live renderer row is green only when mpv reports a CUDA pixel format, CUDA interop, and a configured `gpu`/`gpu-next` VO; the power row distinguishes active High Performance, Adaptive, unmanaged, unconfirmed, and unavailable/failed states.
- Latest v3.1.7 archive: `release_assets/MPV-AC4-nvJPEG2000-Windows-3.1.7-x64.zip` — 69 files, 6 folders, 80,534,631 bytes; 7-Zip integrity check passed. SHA-256: `C60A62F6559B21F53C644F2374BD1CC3909C028BC579356A205625CC37A6B828`. Fixes JPEG 2000 audit defects (`A1`, `A2`, `A4`, `A7`, `A8`, `A11`, `A12`) and CUDA–D3D11 interop validation defects (`C1`, `C2`, `C3`); adds default tests `T70` and `T71` (60/60 suites passed).
- Previous v3.1.6 archive: `release_assets/MPV-AC4-nvJPEG2000-Windows-3.1.6-x64.zip` — 69 files, 6 folders, 80,535,178 bytes; 7-Zip integrity check passed. SHA-256: `4598F99647B120A08F05816430747403FEAE6091E668D5F7534AA01BFF079283`. Adds single-sync frame-threaded system-memory decoding (removes `dtoh_mutex` serialization across DtoH/sync), non-temporal AVX2 copy (`nvjpeg2k_copy_plane_nt`) for `shift == 0` planar output, and overlapped CPU `ff_get_buffer()` with GPU `nvjpeg2kDecode()`.
- Previous v3.1.5 archive: `release_assets/MPV-AC4-nvJPEG2000-Windows-3.1.5-x64.zip` — 69 files, 6 folders, 80,535,296 bytes; 7-Zip integrity check passed. SHA-256: `18F60AE30BA8A81BCE2EBDC7A3CEAFD57876E641BBF77BC03B5FC1B58F6080BB`. Fixes H2 (retains primary CUDA context in `NVJPEG2KPinnedFramePool` so outlived frames free cleanly), adds 256 MiB pool byte cap (H3), logs non-zero `cuDevicePrimaryCtxSetFlags` status (H5), and adds `tests/test_t69_pinned_frame_pool.c` (H4).
- Previous v3.1.4 archive: `release_assets/MPV-AC4-nvJPEG2000-Windows-3.1.4-x64.zip` — 69 files, 6 folders, 80,534,509 bytes; adaptive low-latency CUDA sync (`CU_CTX_SCHED_AUTO` / non-blocking event sync at ≤4 threads) and single-sync system-memory `t1` path.
- Previous v3.1.3 archive: `release_assets/MPV-AC4-nvJPEG2000-Windows-3.1.3-x64.zip` — 69 files, 6 folders, 80,534,003 bytes; 7-Zip integrity check passed. SHA-256: `68404f86386ffce5744391e3b59607edc9dfa851531cfa58d9f6dfa012a30750`. Adds zero-copy pooled pinned `AVFrame` output (`NVJPEG2KPinnedFramePool`) for packed `XYZ12LE` system-memory decoding (+6.90% to +14.49% in T58 `system t1..auto`).
- Previous v3.1.1 archive: `release_assets/MPV-AC4-nvJPEG2000-Windows-3.1.1-x64.zip` — 69 files, 6 folders, 80,530,768 bytes; 7-Zip integrity check passed. SHA-256: `4DA3D727808E8CB3A0981F319BF5EE9FA6A7C26BF0F86AF0A27B43D7E8945554`. The release includes the corrected FFmpeg AC-4 → nvJPEG2000 → VVdeC → dav2d patch chain and fail-closed release guards. The v3.0.0 archive remains available at `release_assets/MPV-AC4-nvJPEG2000-Windows-3.0.0-x64.zip`.
- Historical v2.5.0 archive: `release_assets/MPV-AC4-nvJPEG2000-Windows-2.5.0-x64.zip` — 69 files, 6 folders, 80,716,509 bytes; 7-Zip integrity check passed. SHA-256: `796A09A99D15579BED17F037BD8C89D399FFF5A0B7B8401D7006360731DA56A9`.

## 12. Continuation Checklist for Another AI
1. Read this file and the decoder/test audit reports under `docs/` before changing decoder behavior. The latest full default run (2026-12-25, v3.1.7) passed 60 suites (including `test_t69_pinned_frame_pool`, `test_t70_audit_defects`, and `test_t71_cuda_d3d11_defects`): 0 failures and 0 skips. It includes T59, T60, T67, T68, T69, T70, and T71; the T60 report records 200,000 deterministic mutations and warns that no memory detector was active. T54, T57, T58 and T61 are targeted. T57 records interval counts and per-path maximum overlap under `tests/results/nvjpeg2k_frame_concurrency/`.
2. Run `agent/audit.ps1 -All` when reviewing decoder audit findings; inspect `tests/results/audit/latest.md` and `latest.json`, including evidence and `NEED-INFO`/`SKIPPED` states. Use `tests/test_t59_abi_vs_sdk.ps1 -VerifyRedGreen` when changing loader declarations, `agent/j2k_compare.ps1` for differential color/output checks, and `agent/sanitize.ps1` for allocator thread IDs or available CUDA sanitizers.
3. Run `git_status_all.ps1`, inspect the three repositories, and preserve unrelated user changes.
4. Build with `build_and_test.ps1 -Target Nvjpeg` (or `-Target Ffmpeg`, `-Target Mpv`, or `-Target All` when appropriate), then use the runner and sample results as evidence.
5. For performance claims, repeat hidden A/B tests and report medians plus run spread.
6. Keep source changes in `src/ffmpeg-upstream`, synchronize the patch/repository mirror with `update_nvjpeg_patch.ps1`, and keep `mpv-ac4-repo/src/` synced for any updated decoder files (e.g., `libdav2d.c`, `ac4_parser.c`).
7. Rebuild, run `verify_runtime_dlls.ps1`, validate, and synchronize `MPV PLAYER AC-4/` with `make_release_zip.ps1`.
8. For releases, keep release notes under `docs/releases/` in the workspace or `mpv-ac4-repo/docs/releases/` in the mirror (keep the repo root clean). If the workspace copy exists, `sync_release_repo.ps1` copies it over the mirror copy; otherwise it keeps the mirror copy. Inspect `git_status_all.ps1`, build with `build_and_test.ps1 -Target All -BuildOnly`, then use `prepare_release.ps1` for release preflight, tests, sample verification, packaging, and the final DLL audit. Review `sync_release_repo.ps1` output and publish versioned commits only from `main`; `create_github_release.ps1` pins a new tag to that pushed commit. Finally verify the release URL, asset name, digest, and `nvapi-power=auto`. Run T58 and create a performance comparison table only when the user explicitly requests those measurements; for a requested release comparison, pass `-IncludePerformanceComparison` to `prepare_release.ps1` and include its measured table in that release's notes. Never pass `-Commit`, `-Push`, or `-Overwrite` implicitly.
