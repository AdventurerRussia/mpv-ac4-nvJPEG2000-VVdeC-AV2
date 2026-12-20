param(
    [ValidateRange(1, 100)]
    [int]$Cycles = 5,
    [ValidateRange(1, 60)]
    [int]$Seconds = 3
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$buildExe = Join-Path $root 'mpv-build-cuda-short\mpv.exe'
$playerDir = Join-Path $root 'MPV PLAYER AC-4'
$sampleDir = Join-Path $root 'samples\jpeg2000'
$resultDir = Join-Path $root 'tests\results\cuda_d3d11_lifecycle\latest'
$tempRoot = Join-Path $root 'tmp'
$stage = Join-Path $tempRoot "cuda-d3d11-lifecycle-$PID"

if (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll")) {
    Write-Output 'T32 SKIP: NVIDIA CUDA driver runtime was not detected'
    exit 0
}
foreach ($path in @($buildExe, (Join-Path $playerDir 'mpv.exe'))) {
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Required runtime file is missing: $path"
    }
}

$inputs = @(
    (Join-Path $sampleDir 'test_12bit_1min_144mbps.mkv'),
    (Join-Path $sampleDir 'test_yuv420p10.mkv'),
    (Join-Path $sampleDir 'test_yuv422.mkv'),
    (Join-Path $sampleDir 'test_gray.mkv')
)
$formats = @('cuda[gbrp12]', 'cuda[yuv420p10]', 'cuda[yuv422p]', 'cuda[gray]')
foreach ($path in $inputs) {
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Required lifecycle sample is missing: $path"
    }
}

if (Test-Path -LiteralPath $stage) {
    Remove-Item -LiteralPath $stage -Recurse -Force
}
New-Item -ItemType Directory -Path $stage -Force | Out-Null
New-Item -ItemType Directory -Path $resultDir -Force | Out-Null
Copy-Item -Path (Join-Path $playerDir '*') -Destination $stage -Recurse -Force
Copy-Item -LiteralPath $buildExe -Destination (Join-Path $stage 'mpv.exe') -Force

$forbidden = @(
    'CUDA frame allocation failed',
    'Initializing texture for hardware decoding failed',
    'Failed mapping frame',
    'Mapping hardware decoded surface failed',
    'CUDA_ERROR_',
    'CUDA API error',
    'error decoding frame'
)
$runs = [System.Collections.Generic.List[object]]::new()

function Invoke-Player([string]$Name, [string[]]$ExtraArgs, [string[]]$Files, [string[]]$ExpectedFormats) {
    $logName = "$Name.log"
    $quotedFiles = @($Files | ForEach-Object { '"' + $_ + '"' })
    $arguments = @(
        '--no-config', '--load-scripts=no',
        '--vo=gpu-next', '--gpu-api=d3d11',
        '--hwdec=nvdec,d3d11va', '--hwdec-codecs=all',
        '--vd=jpeg2000_nvjpeg', '--ao=null', '--audio=no',
        '--window-minimized=yes', '--osc=no', '--input-terminal=no',
        '--keep-open=no', '--idle=no', "--end=$Seconds", '--msg-level=all=v,vo/gpu-next/cuda=trace',
        "--log-file=$logName"
    ) + $ExtraArgs + $quotedFiles

    if ($Name -eq 'format_sequence') {
        $arguments += @('--{', '--hwdec=no', ('"' + $inputs[0] + '"'), '--}')
    }
    $process = Start-HiddenTestProcess -FilePath (Join-Path $stage 'mpv.exe') -WorkingDirectory $stage -Arguments $arguments
    $exitCode = Wait-TestExit $process (25 + $Seconds * $ExpectedFormats.Count)
    $logPath = Join-Path $stage $logName
    if (-not (Test-Path -LiteralPath $logPath)) {
        throw "$Name produced no log with exit code $exitCode"
    }
    $text = Get-Content -LiteralPath $logPath -Raw
    Copy-Item -LiteralPath $logPath -Destination (Join-Path $resultDir $logName) -Force
    $bad = @($forbidden | Where-Object { $text -match [regex]::Escape($_) })
    $observed = @([regex]::Matches($text, 'VO: \[gpu-next\] \d+x\d+ ([^\s]+)') |
        ForEach-Object { $_.Groups[1].Value })
    $completed = [regex]::Matches($text, 'finished playback, success').Count
    $ok = $exitCode -eq 0 -and $bad.Count -eq 0 -and
          ($observed -join ',') -eq ($ExpectedFormats -join ',') -and
          $completed -eq $ExpectedFormats.Count -and $text -match 'Calling cu->cuMemcpy2DAsync'
    $runs.Add([PSCustomObject]@{
        name = $Name
        exit_code = $exitCode
        expected_formats = $ExpectedFormats
        observed_formats = $observed
        completed_files = $completed
        forbidden = $bad
        passed = $ok
    })
    if ($ok) {
        Write-Output "[PASS] $Name"
    } else {
        Write-Output "[FAIL] $Name (exit=$exitCode, completed=$completed, formats=$($observed -join ', '), errors=$($bad -join ', '))"
    }
}

try {
    # F6: repeated creation/destruction of the complete staged player.
    for ($i = 1; $i -le $Cycles; $i++) {
        $slot = ($i - 1) % $inputs.Count
        Invoke-Player "lifecycle_$i" @() @($inputs[$slot]) @($formats[$slot])
    }

    # F7: hold more decoded frames through interpolation/display-resample and
    # an explicit larger FFmpeg hardware frame pool.
    Invoke-Player 'queued_frames' @(
        '--interpolation=yes', '--tscale=oversample',
        '--video-sync=display-resample', '--hwdec-extra-frames=8'
    ) @($inputs[0]) @($formats[0])

    # Exercise four CUDA formats in one process followed by software output.
    Invoke-Player 'format_sequence' @() $inputs ($formats + 'gbrp12')

    $passed = @($runs | Where-Object passed).Count
    $failed = $runs.Count - $passed
    $report = [PSCustomObject]@{
        test = 'T32 CUDA-D3D11 lifecycle smoke'
        timestamp_utc = [DateTime]::UtcNow.ToString('o')
        cycles = $Cycles
        seconds_per_run = $Seconds
        runs = @($runs)
        passed = $passed
        failed = $failed
        limitations = @(
            'This test checks all expected output formats and file completions in order.',
            'It does not prove absence of slow VRAM/handle leaks or pixel parity.',
            'Long soak, fault injection, and multi-GPU coverage remain separate work items.'
        )
    }
    $report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $resultDir 'latest.json') -Encoding UTF8
    Write-Output "T32 summary: $passed PASS, $failed FAIL. Report: $resultDir\latest.json"
    exit ([int]($failed -ne 0))
}
finally {
    if (Test-Path -LiteralPath $stage) {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
}
