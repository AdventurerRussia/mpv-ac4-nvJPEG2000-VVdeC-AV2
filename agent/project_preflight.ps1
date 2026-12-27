param(
    [string]$Version = '',
    [switch]$Release,
    [switch]$RequireNvidia,
    [string]$ReleaseStagePath = ''
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$envScript = Join-Path $PSScriptRoot 'env.ps1'

if (Test-Path -LiteralPath $envScript) {
    . $envScript
}

$checks = @()
$requiredFailures = 0

function Add-Check {
    param(
        [string]$Name,
        [bool]$Passed,
        [string]$Details,
        [bool]$Required = $true
    )

    $state = if ($Passed) { 'PASS' } elseif ($Required) { 'FAIL' } else { 'WARN' }
    $color = switch ($state) {
        'PASS' { 'Green' }
        'FAIL' { 'Red' }
        default { 'Yellow' }
    }
    Write-Host ("[{0}] {1}: {2}" -f $state, $Name, $Details) -ForegroundColor $color
    $script:checks += [PSCustomObject]@{
        Name     = $Name
        Passed   = $Passed
        Required = $Required
        Details  = $Details
    }
    if (-not $Passed -and $Required) {
        $script:requiredFailures++
    }
}

function Check-Path {
    param(
        [string]$Name,
        [string]$Path,
        [bool]$Required = $true
    )

    $exists = Test-Path -LiteralPath $Path
    Add-Check $Name $exists ($(if ($exists) { $Path } else { "missing: $Path" })) $Required
}

function Add-ReleaseArtifactFreshness {
    param(
        [string]$Name,
        [string[]]$SourcePaths,
        [string]$ArtifactPath
    )

    $missingSources = @($SourcePaths | Where-Object { -not (Test-Path -LiteralPath $_ -PathType Leaf) })
    if ($missingSources.Count -gt 0) {
        Add-Check $Name $false ("missing build input(s): {0}" -f ($missingSources -join ', '))
        return
    }
    if (-not (Test-Path -LiteralPath $ArtifactPath -PathType Leaf)) {
        Add-Check $Name $false ("missing build artifact: {0}" -f $ArtifactPath)
        return
    }

    $sourceTime = ($SourcePaths | ForEach-Object { (Get-Item -LiteralPath $_ -Force).LastWriteTimeUtc } |
        Sort-Object -Descending | Select-Object -First 1)
    $artifactTime = (Get-Item -LiteralPath $ArtifactPath -Force).LastWriteTimeUtc
    $fresh = $sourceTime -le $artifactTime
    $details = if ($fresh) {
        "build artifact is newer than its tracked inputs: $ArtifactPath"
    } else {
        "build input is newer than artifact (input=$sourceTime, artifact=$artifactTime)"
    }
    Add-Check $Name $fresh $details
}

Write-Host '=== Project preflight ===' -ForegroundColor Cyan
Write-Host ("Root: {0}" -f $projectRoot)

Check-Path 'R: drive' 'R:\'
Check-Path 'test directory' 'R:\tests'
$strayTestExes = @(Get-ChildItem -LiteralPath 'R:\tests' -Filter '*.exe' -File -ErrorAction SilentlyContinue)
Add-Check 'no stray test EXEs in R:\tests' ($strayTestExes.Count -eq 0) ($(if ($strayTestExes.Count -eq 0) { '0 .exe files in R:\tests' } else { "{0} .exe file(s) found in R:\tests (cached builds belong in R:\tmp\test-bin-cache)" -f $strayTestExes.Count })) $false
Check-Path 'FFmpeg install bin' 'R:\install\bin'
Check-Path 'portable player directory' 'R:\MPV PLAYER AC-4'
Check-Path 'MSYS runner' 'R:\agent\msys.ps1'
Check-Path 'FFmpeg executable' 'R:\install\bin\ffmpeg.exe'
Check-Path 'ffprobe executable' 'R:\install\bin\ffprobe.exe'
foreach ($av2SampleName in @('test_av2_10s.ivf', 'test_av2_10s.mkv', 'test_av2_10s.mp4')) {
    Check-Path ("AV2 codec-matrix sample {0}" -f $av2SampleName) (Join-Path 'R:\samples\av2' $av2SampleName)
}
Check-Path 'codec-matrix fixture manifest' 'R:\samples\codec_matrix\manifest.json'
foreach ($codecFixtureName in @('jpeg2000_5s.mkv', 'vvc_5s.mkv', 'av2_5s.mkv')) {
    Check-Path ("codec-matrix fixture {0}" -f $codecFixtureName) (Join-Path 'R:\samples\codec_matrix' $codecFixtureName)
}

$runtimeDlls = @()
if (Test-Path -LiteralPath 'R:\install\bin') {
    $runtimeDlls = @(Get-ChildItem -LiteralPath 'R:\install\bin' -Filter '*.dll' -File)
}
Add-Check 'runtime DLL inventory' ($runtimeDlls.Count -gt 0) ("{0} DLL(s) in R:\install\bin" -f $runtimeDlls.Count)

foreach ($dllName in @('avcodec-63.dll', 'avutil-61.dll')) {
    Check-Path "required runtime $dllName" (Join-Path 'R:\install\bin' $dllName)
}

$repoPath = Join-Path $projectRoot 'mpv-ac4-repo'
Check-Path 'repository mirror directory' $repoPath
Check-Path 'repository mirror .git' (Join-Path $repoPath '.git')

if (Test-Path -LiteralPath (Join-Path $repoPath '.git')) {
    $gitRoot = & git '-c' ("safe.directory={0}" -f $repoPath) '-C' $repoPath 'rev-parse' '--show-toplevel' 2>$null
    Add-Check 'repository mirror is readable by Git' ($LASTEXITCODE -eq 0) ($(if ($LASTEXITCODE -eq 0) { ($gitRoot | Select-Object -First 1) } else { 'git rev-parse failed' }))

    $originUrl = & git '-c' ("safe.directory={0}" -f $repoPath) '-C' $repoPath 'remote' 'get-url' 'origin' 2>$null
    Add-Check 'repository mirror has origin' ($LASTEXITCODE -eq 0 -and $originUrl) ($(if ($LASTEXITCODE -eq 0) { ($originUrl | Select-Object -First 1) } else { 'origin is not configured' }))
}

if ($Release) {
    $sourceGuard = Join-Path $PSScriptRoot 'check_release_sources.ps1'
    $guardOutput = @(& (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File $sourceGuard -Mode Snapshot 2>&1)
    $guardExit = $LASTEXITCODE
    Add-Check 'release sources committed and synchronized' ($guardExit -eq 0) (($guardOutput | ForEach-Object { $_.ToString() }) -join ' ')
    $provenance = Join-Path $PSScriptRoot 'build_provenance.ps1'
    $provenanceOutput = @(& (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File $provenance -Mode Verify 2>&1)
    $provenanceExit = $LASTEXITCODE
    Add-Check 'release build provenance matches current sources' ($provenanceExit -eq 0) (($provenanceOutput | ForEach-Object { $_.ToString() }) -join ' ')
    $testRegistryGuard = Join-Path $PSScriptRoot 'check_test_registry.ps1'
    $testRegistryOutput = @(& (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File $testRegistryGuard -ProjectRoot $projectRoot 2>&1)
    $testRegistryExit = $LASTEXITCODE
    Add-Check 'all tests registered and documented in GEMINI.md' ($testRegistryExit -eq 0) (($testRegistryOutput | ForEach-Object { $_.ToString() }) -join ' ')
    if ($Version -notmatch '^\d+\.\d+\.\d+$') {
        Add-Check 'release version' $false ("invalid version: '$Version' (expected MAJOR.MINOR.PATCH)")
    } else {
        Add-Check 'release version' $true $Version
        $notesCandidates = @(
            (Join-Path $repoPath ("docs\releases\release_notes_{0}.md" -f $Version)),
            (Join-Path $projectRoot ("docs\releases\release_notes_{0}.md" -f $Version))
        )
        $notesPath = $notesCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
        Add-Check 'release notes' ($null -ne $notesPath) ($(if ($notesPath) { $notesPath } else { "missing release_notes_$Version.md" }))
    }

    if (Test-Path -LiteralPath (Join-Path $repoPath '.git')) {
        $releaseBranch = & git '-c' ("safe.directory={0}" -f $repoPath) '-C' $repoPath 'branch' '--show-current' 2>$null
        $branchExit = $LASTEXITCODE
        $releaseBranch = if ($releaseBranch) { ($releaseBranch | Select-Object -First 1).ToString().Trim() } else { '' }
        Add-Check 'release mirror branch' ($branchExit -eq 0 -and $releaseBranch -eq 'main') ($(if ($releaseBranch) { $releaseBranch } else { 'unable to determine current branch' }))
    } else {
        Add-Check 'release mirror branch' $false 'repository mirror is unavailable'
    }

    $sevenZip = @(
        (Get-Command '7z.exe' -ErrorAction SilentlyContinue).Source,
        (Get-Command '7z' -ErrorAction SilentlyContinue).Source,
        'C:\Program Files\7-Zip\7z.exe',
        'C:\Program Files\7-Zip\7zz.exe'
    ) | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
    Add-Check '7-Zip release compressor' ($null -ne $sevenZip) ($(if ($sevenZip) { $sevenZip } else { '7z.exe not found' }))
    Check-Path 'release mpv executable' 'R:\mpv-build-cuda-short\mpv.exe'
    Check-Path 'release libmpv library' 'R:\mpv-build-cuda-short\libmpv-2.dll'
    Check-Path 'release ffmpeg executable' 'R:\install\bin\ffmpeg.exe'

    Add-ReleaseArtifactFreshness 'release FFmpeg decoder build is current' @(
        'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c',
        'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2k_loader.h',
        'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2k_pack.h',
        'R:\src\ffmpeg-upstream\libavutil\hwcontext_cuda.c'
    ) 'R:\install\bin\avcodec-63.dll'
    Add-ReleaseArtifactFreshness 'release mpv build is current' @(
        'R:\src\mpv\video\decode\vd_lavc.c',
        'R:\src\mpv\video\out\hwdec\hwdec_cuda.c',
        'R:\src\mpv\video\out\hwdec\hwdec_cuda_d3d11.c',
        'R:\src\mpv\player\nvapi_pstate.c',
        'R:\src\mpv\options\options.c'
    ) 'R:\mpv-build-cuda-short\mpv.exe'
    Add-ReleaseArtifactFreshness 'release libmpv build is current' @(
        'R:\src\mpv\video\decode\vd_lavc.c',
        'R:\src\mpv\video\out\hwdec\hwdec_cuda.c',
        'R:\src\mpv\video\out\hwdec\hwdec_cuda_d3d11.c',
        'R:\src\mpv\player\nvapi_pstate.c',
        'R:\src\mpv\options\options.c'
    ) 'R:\mpv-build-cuda-short\libmpv-2.dll'

    if ($notesPath) {
        $artifactCheck = Join-Path $PSScriptRoot 'check_release_artifacts.ps1'
        $artifactOutput = @(& (Get-Command 'powershell.exe').Source '-NoProfile' '-ExecutionPolicy' 'Bypass' '-File' $artifactCheck `
            '-Version' $Version `
            '-MpvPath' 'R:\mpv-build-cuda-short\mpv.exe' `
            '-FfmpegPath' 'R:\install\bin\ffmpeg.exe' `
            '-FfprobePath' 'R:\install\bin\ffprobe.exe' `
            '-RuntimeDirectory' 'R:\install\bin' `
            '-NotesPath' $notesPath 2>&1)
        $artifactExit = $LASTEXITCODE
        $artifactDetails = ($artifactOutput | ForEach-Object { $_.ToString() }) -join ' '
        Add-Check 'release binary versions match notes' ($artifactExit -eq 0) $artifactDetails
    }

    $releaseGuard = Join-Path $PSScriptRoot 'check_release_decoder.ps1'
    $guardArguments = @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $releaseGuard,
        '-RuntimeDirectory', 'R:\install\bin'
    )
    if ($ReleaseStagePath) {
        $guardArguments += @('-StageDirectory', $ReleaseStagePath)
    }
    $guardOutput = @(& (Get-Command 'powershell.exe').Source @guardArguments 2>&1)
    $guardExit = $LASTEXITCODE
    $guardDetails = ($guardOutput | ForEach-Object { $_.ToString() }) -join ' '
    Add-Check 'release decoder has no fault-injection markers' ($guardExit -eq 0) $guardDetails
}

if ($RequireNvidia) {
    $nvcudaPath = Join-Path $env:SystemRoot 'System32\nvcuda.dll'
    Check-Path 'NVIDIA CUDA driver' $nvcudaPath
}

$passedCount = @($checks | Where-Object Passed).Count
Write-Host ("Preflight result: {0}/{1} checks passed." -f $passedCount, $checks.Count) -ForegroundColor $(if ($requiredFailures -eq 0) { 'Green' } else { 'Red' })

if ($requiredFailures -gt 0) {
    throw ("Project preflight failed with {0} required check(s). No build, test, or release action is safe to start." -f $requiredFailures)
}
