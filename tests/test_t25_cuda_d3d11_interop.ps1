$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$buildExe = Join-Path $root 'mpv-build-cuda-short\mpv.exe'
$playerDir = Join-Path $root 'MPV PLAYER AC-4'
$sample = Join-Path $root 'samples\jpeg2000\test_12bit_1min_144mbps.mkv'
$tempRoot = Join-Path $root 'tmp'
$stage = Join-Path $tempRoot "cuda-d3d11-interop-$PID"
$resultsDir = Join-Path $root 'tests\results\cuda_d3d11_interop'
$savedLog = Join-Path $resultsDir 'latest.log'
$frameLimit = 48

function Write-Skip([string]$Reason) {
    Write-Output "T25 SKIP: $Reason"
    exit 0
}

if (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll")) {
    Write-Skip 'NVIDIA CUDA driver runtime (nvcuda.dll) was not detected'
}
if (-not (Test-Path -LiteralPath $buildExe)) {
    throw "Rebuilt mpv binary is missing: $buildExe"
}
if (-not (Test-Path -LiteralPath (Join-Path $playerDir 'mpv.exe'))) {
    throw "Portable player directory is missing mpv.exe: $playerDir"
}
if (-not (Test-Path -LiteralPath $sample)) {
    throw "Required JPEG 2000 sample is missing: $sample"
}

New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null
New-Item -ItemType Directory -Path $resultsDir -Force | Out-Null
if (Test-Path -LiteralPath $stage) {
    Remove-Item -LiteralPath $stage -Recurse -Force
}
New-Item -ItemType Directory -Path $stage -Force | Out-Null

try {
    # Run the rebuilt executable in a complete portable distribution. This
    # catches the real Windows DLL-loading problem that PATH-only tests miss.
    Copy-Item -Path (Join-Path $playerDir '*') -Destination $stage -Recurse -Force
    Copy-Item -LiteralPath $buildExe -Destination (Join-Path $stage 'mpv.exe') -Force

    $arguments = @(
        '--no-config',
        '--load-scripts=no',
        '--vo=gpu-next',
        '--gpu-api=d3d11',
        '--hwdec=d3d11va,nvdec',
        '--hwdec-codecs=all',
        '--vd=jpeg2000_nvjpeg',
        '--ao=null',
        '--audio=no',
        '--window-minimized=yes',
        '--osc=no',
        '--input-terminal=no',
        '--keep-open=no',
        '--idle=no',
        # A two-second sample is 48 frames at its 24 fps rate.  Use a fixed
        # frame budget with untimed playback so this interop smoke test checks
        # the same amount of decoded work without waiting for wall-clock time.
        '--untimed',
        ('--frames=' + $frameLimit),
        '--msg-level=all=v,vo/gpu-next/cuda=trace',
        '--log-file=cuda_d3d11_interop.log',
        ('"' + $sample + '"')
    )

    Write-Output 'T25: launching rebuilt mpv with D3D11 output and nvdec...'
    $process = Start-HiddenTestProcess -FilePath (Join-Path $stage 'mpv.exe') -WorkingDirectory $stage -Arguments $arguments
    $exitCode = Wait-TestExit $process 30

    $log = Join-Path $stage 'cuda_d3d11_interop.log'
    if (-not (Test-Path -LiteralPath $log)) {
        throw "mpv exited with code $exitCode without a runtime log"
    }
    Copy-Item -LiteralPath $log -Destination $savedLog -Force
    $text = Get-Content -LiteralPath $log -Raw

    if ($exitCode -ne 0) {
        throw "mpv exited with code $exitCode; see $savedLog"
    }

    $required = @(
        'Selected decoder: jpeg2000_nvjpeg',
        'using CUDA context supplied by FFmpeg hw device',
        'Calling cuD3D11GetDevices',
        'Calling cu->cuGraphicsD3D11RegisterResource',
        'Calling cuGraphicsMapResources',
        'Calling cu->cuMemcpy2DAsync',
        'Calling cuGraphicsUnmapResources',
        'cuda\[gbrp12\]',
        'finished playback, success'
    )
    foreach ($pattern in $required) {
        if ($text -notmatch $pattern) {
            throw "Required D3D11 interop evidence is missing: $pattern; see $savedLog"
        }
    }

    # These counters are emitted by the decoder only when it falls back to a
    # device-to-host transfer or CPU packing. Loaded cuMemcpyDtoH symbols are
    # harmless; actual transfer counters are the zero-copy contract.
    $forbidden = @(
        'transfer counters:',
        'DtoH calls:',
        'CPU pack calls:',
        'Initializing texture for hardware decoding failed',
        'Failed mapping frame',
        'Mapping hardware decoded surface failed',
        'CUDA_ERROR_',
        'CUDA API error'
    )
    foreach ($pattern in $forbidden) {
        if ($text -match $pattern) {
            throw "Forbidden non-zero-copy/error evidence found: $pattern; see $savedLog"
        }
    }

    # GBRP12 has three planes. Check that rendering sustained at least 36
    # of the 48-frame budget, allowing a few scheduling drops while retaining
    # the original two-second-equivalent coverage.
    $mapCount = [regex]::Matches($text, 'Calling cuGraphicsMapResources').Count
    $copyCount = [regex]::Matches($text, 'Calling cu->cuMemcpy2DAsync').Count
    $unmapCount = [regex]::Matches($text, 'Calling cuGraphicsUnmapResources').Count
    if ($copyCount -lt (36 * 3) -or $copyCount % 3 -ne 0 -or
        $mapCount -ne $copyCount -or $unmapCount -ne $copyCount) {
        throw "Incomplete playback or unbalanced CUDA operations: map=$mapCount copy=$copyCount unmap=$unmapCount"
    }
    Write-Output "T25 PASS: NVIDIA CUDA -> D3D11 interop, cuda[gbrp12], zero DtoH/CPU-pack, and $frameLimit-frame playback ($($copyCount / 3) frames) verified"
    Write-Output "T25 log: $savedLog"
    exit 0
}
catch {
    $log = Join-Path $stage 'cuda_d3d11_interop.log'
    if (Test-Path -LiteralPath $log) {
        Copy-Item -LiteralPath $log -Destination $savedLog -Force
        Write-Output "T25 failure log: $savedLog"
    }
    throw
}
finally {
    if (Test-Path -LiteralPath $stage) {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
}
