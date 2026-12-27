param(
    [ValidateSet('Nvjpeg', 'Ffmpeg', 'Mpv', 'All')]
    [string]$Target = 'Nvjpeg',
    [switch]$BuildOnly,
    [switch]$SkipTests,
    [switch]$SkipSamples,
    [switch]$ForceRecompileTests,
    [string]$OnlyTests = ''
)

$ErrorActionPreference = 'Stop'

if ($BuildOnly -and ($SkipTests -or $SkipSamples -or $ForceRecompileTests -or $OnlyTests)) {
    throw '-BuildOnly cannot be combined with test-selection or skip switches.'
}

$projectRoot = Split-Path -Parent $PSScriptRoot
$preflight = Join-Path $PSScriptRoot 'project_preflight.ps1'
$buildDav1d = Join-Path $PSScriptRoot 'build_dav1d.ps1'
$fastNvjpeg = Join-Path $PSScriptRoot 'fast_rebuild_nvjpeg.ps1'
$testRunner = Join-Path $PSScriptRoot 'run_all_tests.ps1'
$sampleRunner = Join-Path $PSScriptRoot 'test_samples_nvjpeg.ps1'
$dllAudit = Join-Path $PSScriptRoot 'verify_runtime_dlls.ps1'
$provenanceScript = Join-Path $PSScriptRoot 'build_provenance.ps1'
$provenancePath = Join-Path $projectRoot 'tests\results\build_provenance\latest.json'
$initialFfmpegHead = ''
$initialMpvHead = ''

function Invoke-ProjectScript {
    param(
        [string]$Path,
        [string[]]$Arguments = @()
    )

    Write-Host ("`n=== {0} ===" -f [System.IO.Path]::GetFileName($Path)) -ForegroundColor Cyan
    & powershell -ExecutionPolicy Bypass -File $Path @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw ("{0} failed with exit code {1}." -f $Path, $LASTEXITCODE)
    }
}

function Invoke-MsysBuild {
    param([string]$Command)

    Write-Host ("`n=== MSYS2 build: {0} ===" -f $Command) -ForegroundColor Cyan
    & powershell -ExecutionPolicy Bypass -File 'R:\agent\msys.ps1' $Command
    if ($LASTEXITCODE -ne 0) {
        throw ("MSYS2 build failed with exit code {0}." -f $LASTEXITCODE)
    }
}

Write-Host ("=== Build and test target: {0} ===" -f $Target) -ForegroundColor Cyan
Invoke-ProjectScript $preflight

if ($Target -eq 'All') {
    # A failed or partial rebuild must never retain an apparently valid
    # attestation from an older build. Ordinary dirty development builds are
    # allowed, but cannot create release provenance.
    if (Test-Path -LiteralPath $provenancePath -PathType Leaf) {
        Remove-Item -LiteralPath $provenancePath -Force
    }
    $ffmpegRoot = Join-Path $projectRoot 'src\ffmpeg-upstream'
    $mpvRoot = Join-Path $projectRoot 'src\mpv'
    $ffStatus = @(& git -c "safe.directory=$ffmpegRoot" -C $ffmpegRoot status --porcelain=v1 --untracked-files=all)
    if ($LASTEXITCODE -ne 0) { throw 'Cannot inspect FFmpeg source status before the build.' }
    $mpvStatus = @(& git -c "safe.directory=$mpvRoot" -C $mpvRoot status --porcelain=v1 --untracked-files=all)
    if ($LASTEXITCODE -ne 0) { throw 'Cannot inspect mpv source status before the build.' }
    if ($ffStatus.Count -eq 0 -and $mpvStatus.Count -eq 0) {
        $ffHeads = @(& git -c "safe.directory=$ffmpegRoot" -C $ffmpegRoot rev-parse HEAD)
        if ($LASTEXITCODE -ne 0) { throw 'Cannot resolve FFmpeg HEAD.' }
        $initialFfmpegHead = [string]$ffHeads[0]
        $mpvHeads = @(& git -c "safe.directory=$mpvRoot" -C $mpvRoot rev-parse HEAD)
        if ($LASTEXITCODE -ne 0) { throw 'Cannot resolve mpv HEAD.' }
        $initialMpvHead = [string]$mpvHeads[0]
    } else {
        Write-Warning 'Sources are dirty; this development build cannot be used for a release.'
    }
}

if ($Target -eq 'Nvjpeg') {
    Invoke-ProjectScript $fastNvjpeg
}
if ($Target -in @('Ffmpeg', 'All')) {
    Invoke-ProjectScript $buildDav1d
    Invoke-MsysBuild 'export PKG_CONFIG_PATH=/r/install/lib/pkgconfig:$PKG_CONFIG_PATH && cd /r/src/ffmpeg-upstream && ./configure --prefix=/r/install --enable-shared --disable-static --disable-doc --disable-debug --enable-gpl --enable-version3 --enable-ffnvcodec --enable-libvvdec --enable-libdav1d --enable-libdav2d && make -j$(nproc) && make install'
}
if ($Target -in @('Mpv', 'All')) {
    Invoke-MsysBuild 'ninja -C /r/mpv-build-cuda-short mpv.exe libmpv-2.dll'
    Invoke-ProjectScript $dllAudit @('-BinaryPath', 'R:\mpv-build-cuda-short\mpv.exe')
}
if ($Target -eq 'All' -and $initialFfmpegHead -and $initialMpvHead) {
    Invoke-ProjectScript $provenanceScript @('-Mode', 'Record',
        '-ExpectedFfmpegHead', $initialFfmpegHead, '-ExpectedMpvHead', $initialMpvHead)
}

if ($BuildOnly) {
    Write-Host 'Build-only mode selected; tests and sample verification are left to the next workflow step.' -ForegroundColor Yellow
} elseif (-not $SkipTests) {
    $testArguments = @()
    if ($ForceRecompileTests) {
        $testArguments += '-ForceRecompile'
    }
    if ($OnlyTests) {
        $testArguments += @('-Only', $OnlyTests)
    }
    Invoke-ProjectScript $testRunner $testArguments
} else {
    Write-Warning 'Regression tests were explicitly skipped.'
}

if (-not $BuildOnly -and -not $SkipSamples) {
    Invoke-ProjectScript $sampleRunner
} elseif (-not $BuildOnly) {
    Write-Warning 'JPEG 2000 sample verification was explicitly skipped.'
}

if ($BuildOnly) {
    Write-Host "`nBuild completed successfully." -ForegroundColor Green
} else {
    Write-Host "`nBuild and verification completed successfully." -ForegroundColor Green
}
