$ErrorActionPreference = 'Stop'

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$configPath = Join-Path $root 'MPV PLAYER AC-4\mpv\mpv.conf'
$packagerPath = Join-Path $root 'agent\make_release_zip.ps1'
$payloadGuardPath = Join-Path $root 'agent\check_release_payload.ps1'
$luaPath = Join-Path $root 'MPV PLAYER AC-4\scripts\jpeg2000_autotune.lua'
$luaTestPath = Join-Path $root 'tests\test_jpeg2000_autotune.lua'
$decoderPath = Join-Path $root 'src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c'
$mpvCodecsPath = Join-Path $root 'src\mpv\common\codecs.c'
$lua = 'R:\msys64\ucrt64\bin\luajit.exe'

function Require-Text([string]$Path, [string]$Pattern, [string]$Description) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "Missing ${Description}: $Path"
    }
    $text = Get-Content -LiteralPath $Path -Raw
    if ($text -notmatch $Pattern) {
        throw "Missing ${Description} evidence '$Pattern' in $Path"
    }
    return $text
}

if (-not (Test-Path -LiteralPath $lua -PathType Leaf)) {
    throw "LuaJIT is required for the autotuner regression: $lua"
}

$config = Require-Text $configPath '(?m)^hwdec=d3d11va,nvdec\s*$' 'D3D11VA-first portable profile'
$active = @($config -split "`r?`n" | ForEach-Object { $_.Trim() } |
    Where-Object { $_ -and -not $_.StartsWith('#') })
foreach ($setting in @(
        'vd=jpeg2000_nvjpeg', 'hwdec=d3d11va,nvdec', 'hwdec-codecs=all',
        'vo=gpu-next', 'gpu-api=d3d11', 'gpu-context=d3d11', 'nvapi-power=auto')) {
    if (@($active | Where-Object { $_ -ceq $setting }).Count -ne 1) {
        throw "Portable profile does not contain exactly one '$setting' setting"
    }
}

$packager = Require-Text $packagerPath 'hwdec=d3d11va,nvdec' 'release packager profile'
$payloadGuard = Require-Text $payloadGuardPath 'hwdec=d3d11va,nvdec' 'release payload profile guard'
$luaSource = Require-Text $luaPath 'select_jpeg2000_cuda' 'JPEG 2000 Lua override'
Require-Text $luaPath 'detect_video_path' 'JPEG 2000 early detection' | Out-Null
Require-Text $luaPath 'codec == "jpeg2000"' 'JPEG 2000 codec classification' | Out-Null
Require-Text $luaPath 'hwdec.*nvdec' 'JPEG 2000 CUDA hwdec setting' | Out-Null
$decoder = Require-Text $decoderPath 'device_type\s*=\s*AV_HWDEVICE_TYPE_CUDA' 'CUDA-only JPEG 2000 hardware config'
$mpvCodecs = Require-Text $mpvCodecsPath 'libdav1d' 'mpv AV1 Dav1d priority source'
if ($mpvCodecs -notmatch 'codec\s*&&\s*strcmp\(codec,\s*"av1"\)\s*==\s*0') {
    throw "mpv AV1 Dav1d priority condition is missing: $mpvCodecsPath"
}

$output = @(& $lua $luaTestPath $luaPath 2>&1)
$exitCode = $LASTEXITCODE
if ($exitCode -ne 0) {
    throw "JPEG 2000 autotuner Lua regression failed with exit code ${exitCode}: $($output -join "`n")"
}
if (($output -join "`n") -notmatch 'jpeg2000 autotune focused regressions: PASS') {
    throw 'JPEG 2000 autotuner Lua regression did not report PASS'
}

Write-Output 'T88 PASS: D3D11VA-first profile, CUDA-only JPEG 2000 selection, AV1 libdav1d priority, and Lua regression verified'
exit 0
