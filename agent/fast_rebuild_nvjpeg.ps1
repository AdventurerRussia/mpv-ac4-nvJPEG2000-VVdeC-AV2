param(
    [ValidateSet('Both', 'Install', 'Player')]
    [string]$DeployTarget = 'Both',
    [switch]$ForceRecompile
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'env.ps1')

Write-Host '=== Fast Rebuilding nvjpeg2kdec & Deploying Runtime ===' -ForegroundColor Cyan
$sw = [System.Diagnostics.Stopwatch]::StartNew()

$makeTarget = 'libavcodec/avcodec-63.dll'
$makeFlags = if ($ForceRecompile) { '-B -j$(nproc)' } else { '-j$(nproc)' }
$makeCommand = "cd /r/src/ffmpeg-upstream && make $makeFlags $makeTarget"
$msysScript = Join-Path $PSScriptRoot 'msys.ps1'
$powershell = (Get-Command powershell.exe -ErrorAction Stop).Source

# Compile only the decoder's FFmpeg target. Make still follows the generated
# dependency files, while -ForceRecompile is available for editors/builds that
# restore an older source timestamp.
Write-Host ("1. Building {0}..." -f $makeTarget) -ForegroundColor Yellow
& $powershell -NoProfile -ExecutionPolicy Bypass -File $msysScript $makeCommand
if ($LASTEXITCODE -ne 0) {
    Write-Host 'ERROR: Build failed!' -ForegroundColor Red
    exit 1
}

$srcDll = 'R:\src\ffmpeg-upstream\libavcodec\avcodec-63.dll'
if (-not (Test-Path -LiteralPath $srcDll -PathType Leaf)) {
    throw "Built decoder DLL was not produced: $srcDll"
}

$destinations = @()
if ($DeployTarget -in @('Both', 'Install')) {
    $destinations += 'R:\install\bin\avcodec-63.dll'
}
if ($DeployTarget -in @('Both', 'Player')) {
    $destinations += 'R:\MPV PLAYER AC-4\avcodec-63.dll'
}

Write-Host ("2. Deploying avcodec-63.dll to {0} target(s)..." -f $destinations.Count) -ForegroundColor Yellow
$sourceHash = (Get-FileHash -LiteralPath $srcDll -Algorithm SHA256).Hash
foreach ($destination in $destinations) {
    $destinationDirectory = Split-Path -Parent $destination
    if (-not (Test-Path -LiteralPath $destinationDirectory -PathType Container)) {
        throw "Deployment directory is missing: $destinationDirectory"
    }

    $same = $false
    if (Test-Path -LiteralPath $destination -PathType Leaf) {
        $same = (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -eq $sourceHash
    }
    if ($same) {
        Write-Host ("  Up to date: {0}" -f $destination) -ForegroundColor DarkGray
    } else {
        Copy-Item -LiteralPath $srcDll -Destination $destination -Force
        Write-Host ("  Deployed: {0}" -f $destination) -ForegroundColor Green
    }

    if ($destination -eq 'R:\MPV PLAYER AC-4\avcodec-63.dll') {
        # Keep the portable distribution's runtime DLL visually hidden.
        attrib +h $destination 2>$null
    }
}

$sw.Stop()
Write-Host ("=== Done in {0} seconds ({1} deploy target; hash {2}) ===" -f
    [math]::Round($sw.Elapsed.TotalSeconds, 2), $DeployTarget, $sourceHash.Substring(0, 12)) -ForegroundColor Green
