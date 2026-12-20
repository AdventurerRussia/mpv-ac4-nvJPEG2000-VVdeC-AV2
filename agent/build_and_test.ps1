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
$fastNvjpeg = Join-Path $PSScriptRoot 'fast_rebuild_nvjpeg.ps1'
$testRunner = Join-Path $PSScriptRoot 'run_all_tests.ps1'
$sampleRunner = Join-Path $PSScriptRoot 'test_samples_nvjpeg.ps1'
$dllAudit = Join-Path $PSScriptRoot 'verify_runtime_dlls.ps1'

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

if ($Target -eq 'Nvjpeg') {
    Invoke-ProjectScript $fastNvjpeg
}
if ($Target -in @('Ffmpeg', 'All')) {
    Invoke-MsysBuild 'cd /r/src/ffmpeg-upstream && make -j$(nproc) && make install'
}
if ($Target -in @('Mpv', 'All')) {
    Invoke-MsysBuild 'ninja -C /r/mpv-build-cuda-short mpv.exe libmpv-2.dll'
    Invoke-ProjectScript $dllAudit @('-BinaryPath', 'R:\mpv-build-cuda-short\mpv.exe')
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
