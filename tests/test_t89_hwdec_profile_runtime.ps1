$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$buildExe = Join-Path $root 'mpv-build-cuda-short\mpv.exe'
$playerDir = Join-Path $root 'MPV PLAYER AC-4'
$sample = Join-Path $root 'samples\jpeg2000\test_12bit.mkv'
$tempRoot = Join-Path $root 'tmp'
$stage = Join-Path $tempRoot "hwdec-profile-runtime-$PID"

function Write-Skip([string]$Reason) {
    Write-Output "T89 SKIP: $Reason"
    exit 0
}

if (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll")) {
    Write-Skip 'NVIDIA CUDA driver runtime (nvcuda.dll) was not detected'
}
foreach ($path in @($buildExe, (Join-Path $playerDir 'mpv.exe'), $sample,
                    (Join-Path $playerDir 'ffprobe.exe'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required runtime input is missing: $path"
    }
}

New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null
if (Test-Path -LiteralPath $stage) {
    Remove-Item -LiteralPath $stage -Recurse -Force
}
New-Item -ItemType Directory -Path $stage -Force | Out-Null

try {
    Copy-Item -Path (Join-Path $playerDir '*') -Destination $stage -Recurse -Force
    Copy-Item -LiteralPath $buildExe -Destination (Join-Path $stage 'mpv.exe') -Force
    # Use an isolated config root so mpv auto-loads the staged executable
    # directory script without reading the developer's user configuration.
    Copy-Item -LiteralPath (Join-Path $stage 'mpv\mpv.conf') `
        -Destination (Join-Path $stage 'mpv.conf') -Force
    $log = Join-Path $stage 'hwdec-profile-runtime.log'
    $arguments = @(
        ('--config-dir=' + $stage), '--load-scripts=yes',
        '--vo=gpu-next', '--gpu-api=d3d11', '--gpu-context=d3d11', '--nvapi-power=off',
        '--hwdec=d3d11va,nvdec', '--hwdec-codecs=all',
        '--vd=jpeg2000_nvjpeg', '--ao=null', '--audio=no',
        '--window-minimized=yes', '--osc=no', '--input-terminal=no', '--keep-open=no', '--idle=no',
        '--untimed', '--frames=4', '--msg-level=all=v',
        ('--log-file=' + $log),
        $sample
    )
    $process = Start-HiddenTestProcess -FilePath (Join-Path $stage 'mpv.exe') `
        -WorkingDirectory $stage -Arguments $arguments
    $exitCode = Wait-TestExit $process 45
    if (-not (Test-Path -LiteralPath $log -PathType Leaf)) {
        throw "mpv exited with code $exitCode without a runtime log"
    }
    $text = Get-Content -LiteralPath $log -Raw
    $savedLog = Join-Path $root 'tests\results\hwdec_profile_runtime\latest.log'
    New-Item -ItemType Directory -Path (Split-Path -Parent $savedLog) -Force | Out-Null
    Copy-Item -LiteralPath $log -Destination $savedLog -Force
    if ($exitCode -ne 0) {
        throw "mpv exited with code $exitCode"
    }
    foreach ($pattern in @(
            'jpeg2000-cuda: selected CUDA JPEG 2000 path',
            'Trying hardware decoding via jpeg2000_nvjpeg-nvdec',
            'Selected decoder: jpeg2000_nvjpeg',
            'Using hardware decoding \(nvdec\)',
            'finished playback, success')) {
        if ($text -notmatch $pattern) {
            throw "Runtime JPEG 2000 profile evidence is missing: $pattern"
        }
    }
    Write-Output 'T89 PASS: executable-directory Lua guard selected nvdec before JPEG 2000 decoder initialization'
    exit 0
}
finally {
    if (Test-Path -LiteralPath $stage) {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
}
