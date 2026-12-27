param(
    [string]$Version = '',
    [switch]$SkipPatchSync,
    [switch]$Commit,
    [switch]$Push,
    [string]$CommitMessage = ''
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$mirrorRoot = Join-Path $projectRoot 'mpv-ac4-repo'
$envScript = Join-Path $PSScriptRoot 'env.ps1'

if ($Push -and -not $Commit) {
    throw '-Push requires -Commit so that only the reviewed staged state is published.'
}
if ($Version -and $Version -notmatch '^\d+\.\d+\.\d+$') {
    throw "Invalid release version '$Version'; expected MAJOR.MINOR.PATCH."
}
if ($Commit) {
    $messageForValidation = if ($CommitMessage) {
        $CommitMessage
    } elseif ($Version) {
        "release(v$Version): synchronize release artifacts and notes"
    } else {
        'chore(sync): synchronize release mirror and decoder snapshots'
    }
    if ($messageForValidation -notmatch '^[a-z]+(?:\([^)]{1,40}\))?:\s+\S' -or
        $messageForValidation -match '^(?:Release|Sync project tooling|update|fix)(?:\s|$)') {
        throw "Commit message '$messageForValidation' does not follow CONTRIBUTING.md. Use '<type>(<scope>): <specific summary>'."
    }
}

if (Test-Path -LiteralPath $envScript) {
    . $envScript
}
if (-not (Test-Path -LiteralPath (Join-Path $mirrorRoot '.git'))) {
    throw "Repository mirror is unavailable: $mirrorRoot"
}
if ($Version -and ($Commit -or $Push)) {
    & (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'check_release_sources.ps1') -Mode Sources
    if ($LASTEXITCODE -ne 0) { throw 'Release synchronization blocked: source repositories are not clean.' }
}

function Invoke-MirrorGit {
    param([string[]]$Arguments)

    $previousErrorAction = $ErrorActionPreference
    try {
        # Git writes harmless CRLF and advice messages to stderr. Capture and
        # display them without letting PowerShell's Stop policy turn them into
        # exceptions; the exit code remains the authoritative result.
        $ErrorActionPreference = 'Continue'
        $output = & git '-c' ("safe.directory={0}" -f $mirrorRoot) '-C' $mirrorRoot @Arguments 2>&1
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $previousErrorAction
    }
    if ($output) {
        $output | ForEach-Object { Write-Host $_ }
    }
    if ($code -ne 0) {
        throw ("git {0} failed with exit code {1}." -f ($Arguments -join ' '), $code)
    }
    return @($output)
}

function Assert-NewFilePatchMatchesSource {
    param(
        [string]$PatchPath,
        [string]$RelativePath,
        [string]$SourcePath
    )

    if (-not (Test-Path -LiteralPath $PatchPath)) {
        throw "Patch file is missing: $PatchPath"
    }
    if (-not (Test-Path -LiteralPath $SourcePath)) {
        throw "Patch source is missing: $SourcePath"
    }

    $patchLines = [System.IO.File]::ReadAllLines($PatchPath)
    $diffMarker = "diff --git a/$RelativePath b/$RelativePath"
    $diffIndices = @()
    for ($i = 0; $i -lt $patchLines.Length; $i++) {
        if ($patchLines[$i] -ceq $diffMarker) {
            $diffIndices += $i
        }
    }
    if ($diffIndices.Count -ne 1) {
        throw "Expected one patch section for $RelativePath; found $($diffIndices.Count)."
    }

    $newFileMarker = "+++ b/$RelativePath"
    $markerIndex = [Array]::IndexOf($patchLines, $newFileMarker, $diffIndices[0])
    if ($markerIndex -lt 0) {
        throw "Patch section for $RelativePath has no new-file header."
    }

    $hunkStart = -1
    for ($i = $markerIndex + 1; $i -lt $patchLines.Length; $i++) {
        if ($patchLines[$i].StartsWith('@@')) {
            $hunkStart = $i + 1
            break
        }
        if ($patchLines[$i].StartsWith('diff --git ')) {
            break
        }
    }
    if ($hunkStart -lt 0) {
        throw "Patch section for $RelativePath has no content hunk."
    }

    $addedLines = [System.Collections.Generic.List[string]]::new()
    for ($i = $hunkStart; $i -lt $patchLines.Length; $i++) {
        $line = $patchLines[$i]
        if ($line.StartsWith('diff --git ')) {
            break
        }
        if ($line.StartsWith('+')) {
            $addedLines.Add($line.Substring(1))
            continue
        }
        if ($line.StartsWith('\')) {
            continue
        }
        break
    }

    $patchText = [string]::Join("`n", $addedLines.ToArray()) + "`n"
    $sourceText = [System.IO.File]::ReadAllText($SourcePath)
    $sourceText = ($sourceText -replace "`r`n", "`n") -replace "`r", "`n"
    if ($patchText -cne $sourceText) {
        throw "Patch content for $RelativePath does not match the current source file."
    }
}

if ($Version -and ($Commit -or $Push)) {
    $releaseBranch = (Invoke-MirrorGit @('branch', '--show-current') | Select-Object -First 1).Trim()
    if ($releaseBranch -ne 'main') {
        throw "Versioned release commits must be made from main; current branch is '$releaseBranch'. No commit or push was performed."
    }
}

if ($Commit) {
    $stagedFiles = & git '-c' ("safe.directory={0}" -f $mirrorRoot) '-C' $mirrorRoot 'diff' '--cached' '--name-only' 2>&1
    $stagedExit = $LASTEXITCODE
    if ($stagedExit -ne 0) {
        throw 'Unable to inspect the Git index before staging release files.'
    }
    if (@($stagedFiles | Where-Object { $_ -and $_.ToString().Trim() }).Count -gt 0) {
        throw 'The Git index already contains staged changes. Commit or unstage them before using sync_release_repo.ps1 -Commit.'
    }
}

if ($Version -and $Push) {
    Invoke-MirrorGit @('fetch', 'origin', 'main') | Out-Null
    $remoteIsAncestor = & git '-c' ("safe.directory={0}" -f $mirrorRoot) '-C' $mirrorRoot 'merge-base' '--is-ancestor' 'origin/main' 'HEAD' 2>&1
    $ancestorExit = $LASTEXITCODE
    if ($ancestorExit -ne 0) {
        throw 'Local main is not ahead of origin/main. Fetch/fast-forward main before creating and pushing a versioned release commit.'
    }
}

Write-Host '=== Synchronizing release mirror ===' -ForegroundColor Cyan

$releaseNotesSync = Join-Path $PSScriptRoot 'sync_release_notes.ps1'
if (Test-Path -LiteralPath $releaseNotesSync) {
    & powershell -NoProfile -ExecutionPolicy Bypass -File $releaseNotesSync `
        -ProjectRoot $projectRoot -MirrorRoot $mirrorRoot
    if ($LASTEXITCODE -ne 0) {
        throw "Release note synchronization failed with exit code $LASTEXITCODE."
    }
}

if (-not $SkipPatchSync) {
    $patchSync = Join-Path $PSScriptRoot 'update_nvjpeg_patch.ps1'
    if (Test-Path -LiteralPath $patchSync) {
        & powershell -ExecutionPolicy Bypass -File $patchSync
        if ($LASTEXITCODE -ne 0) {
            throw "Patch synchronization failed with exit code $LASTEXITCODE."
        }
    }
}

Assert-NewFilePatchMatchesSource `
    -PatchPath (Join-Path $projectRoot 'patches\mpv-0.42.0-nvapi-power-profile.patch') `
    -RelativePath 'player/nvapi_pstate.c' `
    -SourcePath (Join-Path $projectRoot 'src\mpv\player\nvapi_pstate.c')
Assert-NewFilePatchMatchesSource `
    -PatchPath (Join-Path $projectRoot 'patches\mpv-0.42.0-nvapi-power-profile.patch') `
    -RelativePath 'player/nvapi_pstate.h' `
    -SourcePath (Join-Path $projectRoot 'src\mpv\player\nvapi_pstate.h')
Assert-NewFilePatchMatchesSource `
    -PatchPath (Join-Path $projectRoot 'patches\mpv-0.42.0-cuda-d3d11-interop.patch') `
    -RelativePath 'video/out/hwdec/hwdec_cuda_d3d11.c' `
    -SourcePath (Join-Path $projectRoot 'src\mpv\video\out\hwdec\hwdec_cuda_d3d11.c')
Write-Host '  verified all new mpv patch files against the current source.' -ForegroundColor Green

$filesToSync = @(
    'CONTRIBUTING.md',
    '.gitattributes',
    'GEMINI.md',
    'README.md',
    'README.ru.md',
    'docs/jpeg2000_decoder_audit_2.9.0_2026-12-19.md',
    'docs/jpeg2000_cuda_format_matrix_2026-12-07.md',
    'docs/jpeg2000_cuda_format_matrix_2026-12-13.md',
    'agent/update_nvjpeg_patch.ps1',
    'agent/project_preflight.ps1',
    'agent/check_release_decoder.ps1',
    'agent/check_release_artifacts.ps1',
    'agent/check_test_registry.ps1',
    'agent/prepare_codec_matrix.ps1',
    'agent/prepare_release.ps1',
    'agent/sync_release_repo.ps1',
    'agent/create_github_release.ps1',
    'agent/sync_release_notes.ps1',
    'agent/build_and_test.ps1',
    'agent/build_dav1d.ps1',
    'agent/run_all_tests.ps1',
    'agent/verify_runtime_dlls.ps1',
    'agent/git_status_all.ps1',
    'patches/mpv-0.42.0-cuda-d3d11-interop.patch',
    'patches/mpv-0.42.0-libvvdec-priority.patch',
    'patches/mpv-0.42.0-dav1d-priority.patch',
    'patches/mpv-0.42.0-nvapi-power-profile.patch',
    'patches/mpv-0.42.0-av2.patch',
    'patches/mpv-0.42.0-nvjpeg2k-zero-copy.patch',
    'patches/ffmpeg-9.0.2-ac4.patch',
    'patches/ffmpeg-9.0.2-libdav2d.patch',
    'scripts/jpeg2000_autotune.lua',
    'tests/test_process.ps1',
    'tests/test_t58_performance_ab.ps1',
    'tests/results/cuda_d3d11_xyz12/reference/fixed_cuda.rgba64le'
)

# The published runner depends on the source test suite and helper scripts.
# Select numbered tests plus explicitly named helpers; never copy arbitrary
# workspace files, executables, result artifacts, media, toolchains or caches.
$testHelperNames = @(
    'benchmark_t23_simd_pack.c', 'j2k_parser_fuzz.c',
    'jpeg2000_api_helpers.h', 'jpeg2000_extended.py', 'jpeg2000_fixture_encode.c',
    'nvapi_pstate_ctl.py', 't61_flush_recovery_helper.c', 'test_nvapi_drs.c',
    'test_process.ps1', 'test_jpeg2000_color_precision.py',
    'test_jpeg2000_low_precision_range.py', 'test_jpeg2000_yuv_hint.py',
    'test_release_source_guard.ps1', 'test_release_payload_guard.py', 'test_build_provenance.py',
    'test_release_upload_guard.py', 'test_jpeg2000_autotune.lua'
)
$agentSourceNames = @(
    'audit.ps1', 'benchmark_nvjpeg2k_pack.ps1', 'build_and_test.ps1', 'build_provenance.ps1',
    'build_fault_injection.ps1', 'check_release_artifacts.ps1',
    'check_release_decoder.ps1', 'check_release_sources.ps1', 'check_release_payload.ps1', 'create_github_release.ps1', 'dev.ps1',
    'doc_tool.py', 'docs.ps1', 'doctor.ps1', 'env.ps1',
    'fast_rebuild_nvjpeg.ps1', 'fault_injection_overlay.py', 'git_status_all.ps1',
    'red_baseline_build.ps1',
    'iterate_nvjpeg.ps1', 'j2k_compare.ps1', 'j2k_tools.py', 'make_release_zip.ps1',
    'make_test_streams.ps1', 'msys.ps1', 'parser_fuzz.py', 'prepare_codec_matrix.ps1',
    'prepare_release.ps1', 'project_preflight.ps1', 'run_all_tests.ps1', 'sanitize.ps1',
    'sync_release_notes.ps1', 'sync_release_repo.ps1', 'test_samples_nvjpeg.ps1', 'test_t59_abi_vs_sdk.py',
    'update_nvjpeg_patch.ps1', 'verify_runtime_dlls.ps1'
)
$testSourceFiles = @(Get-ChildItem -LiteralPath (Join-Path $projectRoot 'tests') -File |
    Where-Object { $_.Name -match '^test_t\d{2}_[\w]+\.(c|ps1|py)$' -or
                   $_.Name -in $testHelperNames } |
    Sort-Object Name | ForEach-Object { 'tests/' + $_.Name })
$helperSourceFiles = @($agentSourceNames | ForEach-Object { 'agent/' + $_ })
if (-not ($testSourceFiles -contains 'tests/test_t63_jp2_resolution.c') -or
    -not ($testSourceFiles -contains 'tests/test_t69_pinned_frame_pool.c') -or
    -not ($testSourceFiles -contains 'tests/test_jpeg2000_color_precision.py') -or
    -not ($testSourceFiles -contains 'tests/test_release_source_guard.ps1') -or
    -not ($testSourceFiles -contains 'tests/test_release_payload_guard.py') -or
    -not ($testSourceFiles -contains 'tests/test_build_provenance.py') -or
    -not ($testSourceFiles -contains 'tests/test_release_upload_guard.py') -or
    -not ($helperSourceFiles -contains 'agent/j2k_compare.ps1')) {
    throw 'Required JPEG 2000 regression or helper sources are missing; refusing an incomplete synchronization.'
}
$filesToSync = @($filesToSync + $testSourceFiles + $helperSourceFiles + 'tests/audit/findings.json' |
    Select-Object -Unique)
$releaseNoteFiles = @(Get-ChildItem -LiteralPath (Join-Path $projectRoot 'docs\releases') -Filter 'release_notes_*.md' -File |
    Where-Object { $_.Name -match '^release_notes_\d+\.\d+\.\d+\.md$' } |
    ForEach-Object { 'docs/releases/' + $_.Name })
$filesToSync = @($filesToSync + $releaseNoteFiles | Select-Object -Unique)

foreach ($relativePath in $filesToSync) {
    # The portable player folder is the current source of the GUI-updated
    # autotuner. Keep the release mirror in sync so make_release_zip.ps1 cannot
    # package an older script from its previous mirror copy.
    $sourcePath = if ($relativePath -eq 'scripts/jpeg2000_autotune.lua') {
        Join-Path $projectRoot 'MPV PLAYER AC-4\scripts\jpeg2000_autotune.lua'
    } else {
        Join-Path $projectRoot $relativePath
    }
    $destinationPath = Join-Path $mirrorRoot $relativePath
    if (-not (Test-Path -LiteralPath $sourcePath)) {
        throw "Cannot synchronize missing source file: $sourcePath"
    }
    $destinationDirectory = Split-Path -Parent $destinationPath
    New-Item -ItemType Directory -Path $destinationDirectory -Force | Out-Null
    Copy-Item -LiteralPath $sourcePath -Destination $destinationPath -Force
    if ($relativePath -eq 'scripts/jpeg2000_autotune.lua') {
        $sourceHash = (Get-FileHash -LiteralPath $sourcePath -Algorithm SHA256).Hash
        $destinationHash = (Get-FileHash -LiteralPath $destinationPath -Algorithm SHA256).Hash
        if ($sourceHash -ne $destinationHash) {
            throw 'Synchronized JPEG 2000 autotuner does not match the portable player source.'
        }
    }
    Write-Host ("  synced {0}" -f $relativePath)
}

if ($Version) {
    $rootNotes = Join-Path $projectRoot ("docs\releases\release_notes_{0}.md" -f $Version)
    $mirrorNotes = Join-Path $mirrorRoot ("docs\releases\release_notes_{0}.md" -f $Version)
    if (Test-Path -LiteralPath $rootNotes) {
        Copy-Item -LiteralPath $rootNotes -Destination $mirrorNotes -Force
        Write-Host ("  synced docs/releases/release_notes_{0}.md" -f $Version)
    } elseif (-not (Test-Path -LiteralPath $mirrorNotes)) {
        throw "Release notes not found in either location: $rootNotes or $mirrorNotes"
    } else {
        Write-Host ("  kept existing mirror release notes: {0}" -f $mirrorNotes)
    }
}

if ($Version -and ($Commit -or $Push)) {
    & (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'check_release_sources.ps1') -Mode Snapshot
    if ($LASTEXITCODE -ne 0) { throw 'Release synchronization blocked: source snapshots or patch chain are inconsistent.' }
}

# A unified patch represents an empty context line with one leading space.
# When the patch file itself is changed, Git's outer diff reports those
# required prefix spaces as trailing whitespace.  The patch-chain test already
# validates every unified patch by applying it to a clean source tree, so keep
# diff --check focused on ordinary project files here.
Invoke-MirrorGit @('diff', '--check', '--', '.', ':(exclude)patches/*.patch') | Out-Null
$status = Invoke-MirrorGit @('status', '--short')
if (-not $status) {
    if ($Push) {
        & (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'check_release_sources.ps1') -Mode Publish
        if ($LASTEXITCODE -ne 0) { throw 'Release push blocked: source guard failed.' }
        & (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'build_provenance.ps1') -Mode Verify
        if ($LASTEXITCODE -ne 0) { throw 'Release push blocked: build provenance check failed.' }
        $branch = (Invoke-MirrorGit @('branch', '--show-current') | Select-Object -First 1).Trim()
        if (-not $branch) {
            throw 'Cannot push: the mirror has no current branch.'
        }
        $pushRef = if ($Version) { 'HEAD:refs/heads/main' } else { $branch }
        Invoke-MirrorGit @('push', 'origin', $pushRef) | Out-Null
        $pushTarget = if ($Version) { 'main' } else { $branch }
        Write-Host ("Mirror is clean; pushed existing commits to origin/{0}." -f $pushTarget) -ForegroundColor Green
    } else {
        Write-Host 'Mirror is already clean; nothing to commit.' -ForegroundColor Green
    }
    return
}

if (-not $Commit) {
    Write-Host 'Synchronization complete. Review the status above; no commit or push was performed.' -ForegroundColor Yellow
    return
}

$stagePaths = @(
    'CONTRIBUTING.md',
    '.gitattributes',
    'GEMINI.md',
    'README.md',
    'README.ru.md',
    'docs/jpeg2000_decoder_audit_2.9.0_2026-12-19.md',
    'docs/jpeg2000_cuda_format_matrix_2026-12-07.md',
    'docs/jpeg2000_cuda_format_matrix_2026-12-13.md',
    'agent/update_nvjpeg_patch.ps1',
    'agent/project_preflight.ps1',
    'agent/check_release_decoder.ps1',
    'agent/check_release_artifacts.ps1',
    'agent/check_test_registry.ps1',
    'agent/prepare_codec_matrix.ps1',
    'agent/prepare_release.ps1',
    'agent/sync_release_repo.ps1',
    'agent/create_github_release.ps1',
    'agent/sync_release_notes.ps1',
    'agent/build_and_test.ps1',
    'agent/build_dav1d.ps1',
    'agent/run_all_tests.ps1',
    'agent/verify_runtime_dlls.ps1',
    'agent/git_status_all.ps1',
    'patches/mpv-0.42.0-cuda-d3d11-interop.patch',
    'patches/mpv-0.42.0-libvvdec-priority.patch',
    'patches/mpv-0.42.0-dav1d-priority.patch',
    'patches/mpv-0.42.0-nvapi-power-profile.patch',
    'patches/mpv-0.42.0-av2.patch',
    'patches/mpv-0.42.0-nvjpeg2k-zero-copy.patch',
    'patches/ffmpeg-9.0.2-ac4.patch',
    'patches/ffmpeg-9.0.2-libdav2d.patch',
    'src/nvjpeg2kdec.c',
    'src/nvjpeg2k_loader.h',
    'src/nvjpeg2k_pack.h',
    'scripts/jpeg2000_autotune.lua',
    'patches/ffmpeg-9.0.2-nvjpeg2k.patch',
    'tests/test_process.ps1',
    'tests/test_t58_performance_ab.ps1'
)
$stagePaths = @($stagePaths + $testSourceFiles + $helperSourceFiles + 'tests/audit/findings.json' |
    Select-Object -Unique)
if ($Version) {
    $stagePaths += "docs/releases/release_notes_$Version.md"
}
$stagePaths = @($stagePaths | Where-Object { Test-Path -LiteralPath (Join-Path $mirrorRoot $_) })

$addArguments = @('add', '--') + $stagePaths
Invoke-MirrorGit $addArguments | Out-Null
$cachedCheck = & git '-c' ("safe.directory={0}" -f $mirrorRoot) '-C' $mirrorRoot 'diff' '--cached' '--quiet' '--exit-code' 2>&1
$cachedCode = $LASTEXITCODE
if ($cachedCode -eq 0) {
    Write-Host 'Selected synchronized files produced no staged changes.' -ForegroundColor Green
    return
}
if ($cachedCode -ne 1) {
    throw 'Unable to inspect staged mirror changes.'
}

if (-not $CommitMessage) {
    $CommitMessage = if ($Version) {
        "release(v$Version): synchronize release artifacts and notes"
    } else {
        'chore(sync): synchronize release mirror and decoder snapshots'
    }
}
if ($CommitMessage -notmatch '^[a-z]+(?:\([^)]{1,40}\))?:\s+\S' -or
    $CommitMessage -match '^(?:Release|Sync project tooling|update|fix)(?:\s|$)') {
    throw "Commit message '$CommitMessage' does not follow CONTRIBUTING.md. Use '<type>(<scope>): <specific summary>'."
}
Invoke-MirrorGit @('commit', '-m', $CommitMessage) | Out-Null

if ($Push) {
    & (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'check_release_sources.ps1') -Mode Publish
    if ($LASTEXITCODE -ne 0) { throw 'Release push blocked: source guard failed.' }
    & (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'build_provenance.ps1') -Mode Verify
    if ($LASTEXITCODE -ne 0) { throw 'Release push blocked: build provenance check failed.' }
    $branch = (Invoke-MirrorGit @('branch', '--show-current') | Select-Object -First 1).Trim()
    if (-not $branch) {
        throw 'Cannot push: the mirror has no current branch.'
    }
    $pushRef = if ($Version) { 'HEAD:refs/heads/main' } else { $branch }
    Invoke-MirrorGit @('push', 'origin', $pushRef) | Out-Null
    $pushTarget = if ($Version) { 'main' } else { $branch }
    Write-Host ("Pushed origin/{0}." -f $pushTarget) -ForegroundColor Green
} else {
    Write-Host 'Committed locally. No push was performed.' -ForegroundColor Green
}
