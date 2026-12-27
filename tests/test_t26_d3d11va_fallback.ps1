$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$buildExe = Join-Path $root 'mpv-build-cuda-short\mpv.exe'
$playerDir = Join-Path $root 'MPV PLAYER AC-4'
$sample = Join-Path $root 'samples\test_h264.mp4'
$tempRoot = Join-Path $root 'tmp'
$stage = Join-Path $tempRoot "d3d11va-fallback-$PID"
$resultsDir = Join-Path $root 'tests\results\d3d11va_fallback'
$autoLog = Join-Path $resultsDir 'automatic-profile.log'
$forcedLog = Join-Path $resultsDir 'forced-d3d11va.log'

if (-not (Test-Path -LiteralPath $buildExe)) {
    throw "Rebuilt mpv binary is missing: $buildExe"
}
if (-not (Test-Path -LiteralPath $sample)) {
    throw "Required H.264 sample is missing: $sample"
}

New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null
New-Item -ItemType Directory -Path $resultsDir -Force | Out-Null
if (Test-Path -LiteralPath $stage) {
    Remove-Item -LiteralPath $stage -Recurse -Force
}
New-Item -ItemType Directory -Path $stage -Force | Out-Null

function Start-HiddenPlayback {
    param(
        [string]$LogName,
        [string[]]$ExtraArguments
    )

    $args = @(
        '--no-config',
        '--load-scripts=no',
        '--vo=gpu-next',
        '--gpu-api=d3d11',
        '--gpu-context=d3d11',
        '--ao=null',
        '--audio=no',
        '--window-minimized=yes',
        '--osc=no',
        '--input-terminal=no',
        '--keep-open=no',
        '--idle=no',
        '--frames=12',
        '--msg-level=all=v',
        ('--log-file=' + $LogName)
    ) + $ExtraArguments + @('"' + $sample + '"')

    $process = Start-HiddenTestProcess -FilePath (Join-Path $stage 'mpv.exe') -WorkingDirectory $stage -Arguments $args
    return [pscustomobject]@{ LogName = $LogName; Process = $process }
}

function Complete-HiddenPlayback {
    param([object]$Run)

    $exitCode = Wait-TestExit $Run.Process 25
    $log = Join-Path $stage $Run.LogName
    if (-not (Test-Path -LiteralPath $log)) {
        throw "mpv exited with code $exitCode without $($Run.LogName)"
    }
    $text = Get-Content -LiteralPath $log -Raw
    if ($exitCode -ne 0) {
        throw "mpv exited with code $exitCode in $($Run.LogName)"
    }
    return $text
}

try {
    Copy-Item -Path (Join-Path $playerDir '*') -Destination $stage -Recurse -Force
    Copy-Item -LiteralPath $buildExe -Destination (Join-Path $stage 'mpv.exe') -Force

    $config = Get-Content -LiteralPath (Join-Path $stage 'mpv\mpv.conf') -Raw
    $globalConfig = ($config -split '(?m)^\s*\[[^\]\r\n]+\]\s*$', 2)[0]
    $required = @{ 'gpu-api' = 'd3d11'; 'gpu-context' = 'd3d11'; hwdec = 'd3d11va,nvdec'; 'hwdec-codecs' = 'all' }
    foreach ($key in $required.Keys) {
        $assignments = [regex]::Matches($globalConfig, ('(?m)^[ \t]*{0}[ \t]*=[ \t]*([^#\r\n]+)' -f [regex]::Escape($key)))
        if (-not $assignments.Count -or $assignments[$assignments.Count - 1].Groups[1].Value.Trim().Trim('"') -ne $required[$key]) {
            throw "Automatic GPU profile requires $key=$($required[$key])"
        }
    }

    # Launch the D3D11VA-first automatic profile and a forced-D3D11VA check
    # concurrently. The automatic profile should select D3D11VA for H.264;
    # CUDA-only decoders such as jpeg2000_nvjpeg use the later nvdec entry.
    $autoRun = Start-HiddenPlayback -LogName 'automatic-profile.log' -ExtraArguments @(
        '--hwdec=d3d11va,nvdec',
        '--hwdec-codecs=all'
    )
    $forcedRun = Start-HiddenPlayback -LogName 'forced-d3d11va.log' -ExtraArguments @(
        '--hwdec=d3d11va',
        '--hwdec-codecs=h264'
    )
    $automatic = Complete-HiddenPlayback $autoRun
    Copy-Item -LiteralPath (Join-Path $stage 'automatic-profile.log') -Destination $autoLog -Force
    foreach ($pattern in 'Selected decoder: h264',
                           'Trying hardware decoding via h264-d3d11va',
                           'Using hardware decoding \(d3d11va\)',
                           'VO: \[gpu-next\][^\r\n]* d3d11\[nv12\]',
                           'finished playback, success') {
        if ($automatic -notmatch $pattern) {
            throw "Automatic NVIDIA/AMD profile evidence is missing: $pattern"
        }
    }

    # Exercise the fallback target explicitly as a vendor-neutral D3D11VA
    # smoke test. The same path is used after nvdec is rejected on AMD.
    $forced = Complete-HiddenPlayback $forcedRun
    Copy-Item -LiteralPath (Join-Path $stage 'forced-d3d11va.log') -Destination $forcedLog -Force
    foreach ($pattern in 'Trying hardware decoding via h264-d3d11va',
                           'Using hardware decoding \(d3d11va\)',
                           'VO: \[gpu-next\][^\r\n]* d3d11\[nv12\]',
                           'finished playback, success') {
        if ($forced -notmatch $pattern) {
            throw "D3D11VA fallback evidence is missing: $pattern"
        }
    }

    # Keep an explicit reverse-order fallback check as a regression for the
    # case where a caller requests NVDEC first and CUDA rejects its device.
    $fallbackRun = Start-HiddenPlayback -LogName 'failed-nvdec.log' -ExtraArguments @(
        '--hwdec=nvdec,d3d11va', '--hwdec-codecs=h264', '--cuda-decode-device=31'
    )
    $fallback = Complete-HiddenPlayback $fallbackRun
    Copy-Item -LiteralPath (Join-Path $stage 'failed-nvdec.log') -Destination $resultsDir -Force
    if ($fallback -notmatch 'CUDA_ERROR_INVALID_DEVICE' -or
        $fallback -notmatch 'VO: \[gpu-next\][^\r\n]* d3d11\[nv12\]' -or
        $fallback -notmatch 'finished playback, success') {
        throw 'Explicit NVDEC failure did not fall through to D3D11VA'
    }

    Write-Output 'T26 PASS: ordered d3d11va -> nvdec profile, D3D11VA H.264 playback, and explicit NVDEC fallback verified'
    Write-Output "T26 logs: $autoLog; $forcedLog"
    exit 0
}
catch {
    foreach ($name in 'automatic-profile.log', 'forced-d3d11va.log') {
        $source = Join-Path $stage $name
        if (Test-Path -LiteralPath $source) {
            Copy-Item -LiteralPath $source -Destination (Join-Path $resultsDir $name) -Force
        }
    }
    throw
}
finally {
    if (Test-Path -LiteralPath $stage) {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
}
