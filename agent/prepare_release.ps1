param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^\d+\.\d+\.\d+$')]
    [string]$Version,
    [string]$OutputDir = '',
    [switch]$IncludePerformanceComparison,
    [string]$PerformanceBaselineVersion = '2.8.0',
    [string]$PerformanceInputPath = '',
    [switch]$SkipTests,
    [switch]$SkipSamples
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$preflight = Join-Path $PSScriptRoot 'project_preflight.ps1'
$testRunner = Join-Path $PSScriptRoot 'run_all_tests.ps1'
$sampleRunner = Join-Path $PSScriptRoot 'test_samples_nvjpeg.ps1'
$dllAudit = Join-Path $PSScriptRoot 'verify_runtime_dlls.ps1'
$packager = Join-Path $PSScriptRoot 'make_release_zip.ps1'

function Invoke-ProjectScript {
    param(
        [string]$Path,
        [string[]]$Arguments
    )

    Write-Host ("`n=== {0} ===" -f [System.IO.Path]::GetFileName($Path)) -ForegroundColor Cyan
    & powershell -ExecutionPolicy Bypass -File $Path @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw ("{0} failed with exit code {1}. Release preparation stopped." -f $Path, $LASTEXITCODE)
    }
}

Write-Host ("=== Preparing release {0} ===" -f $Version) -ForegroundColor Cyan
Write-Host 'This script verifies and packages existing builds. Run build_and_test.ps1 -Target All -BuildOnly first when source inputs have changed.' -ForegroundColor DarkCyan

Invoke-ProjectScript $preflight @('-Version', $Version, '-Release')

if (-not $SkipTests) {
    $testArguments = @()
    if ($IncludePerformanceComparison) {
        $testArguments += @(
            '-IncludePerformanceComparison',
            '-PerformanceBaselineVersion', $PerformanceBaselineVersion,
            '-PerformanceCandidateVersion', $Version
        )
        if ($PerformanceInputPath) {
            $testArguments += @('-PerformanceInputPath', $PerformanceInputPath)
        }
        Write-Host 'The explicitly requested T58 version-performance comparison is enabled.' -ForegroundColor Yellow
    }
    Invoke-ProjectScript $testRunner $testArguments
} else {
    Write-Warning 'Full regression tests were explicitly skipped.'
    if ($IncludePerformanceComparison) {
        Write-Warning 'The explicitly requested version-performance comparison was not run because -SkipTests was supplied.'
    }
}

if (-not $SkipSamples) {
    Invoke-ProjectScript $sampleRunner @()
} else {
    Write-Warning 'JPEG 2000 sample verification was explicitly skipped.'
}

$packageArguments = @('-Version', $Version)
if ($OutputDir) {
    $packageArguments += @('-OutputDir', $OutputDir)
}
Invoke-ProjectScript $packager $packageArguments
Invoke-ProjectScript $dllAudit @('-BinaryPath', 'R:\MPV PLAYER AC-4\mpv.exe')

$resolvedOutputDir = if ($OutputDir) { $OutputDir } else { "R:\release_assets_$Version" }
$zipPath = Join-Path $resolvedOutputDir "MPV-AC4-nvJPEG2000-Windows-$Version-x64.zip"
if (-not (Test-Path -LiteralPath $zipPath)) {
    throw "Release package was not produced: $zipPath"
}

Write-Host "`nRelease preparation completed successfully." -ForegroundColor Green
Write-Host ("Archive: {0}" -f $zipPath)
Write-Host 'Next steps: review the mirror sync, commit/push from main, then create the GitHub release.'
