$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$buildExe = Join-Path $root 'mpv-build-cuda-short\mpv.exe'
$playerDir = Join-Path $root 'MPV PLAYER AC-4'
$sample = Join-Path $root 'samples\jpeg2000\test_12bit_1min_144mbps.mkv'
$resultDir = Join-Path $root 'tests\results\cuda_d3d11_pixel_parity\latest'
$stage = Join-Path $root "tmp\cuda-d3d11-pixel-$PID"

if (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll")) {
    Write-Output 'T33 SKIP: NVIDIA CUDA driver runtime was not detected'
    exit 0
}
foreach ($path in @($buildExe, (Join-Path $playerDir 'mpv.exe'), $sample)) {
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Required pixel-parity file is missing: $path"
    }
}

if (Test-Path -LiteralPath $stage) {
    Remove-Item -LiteralPath $stage -Recurse -Force
}
New-Item -ItemType Directory -Path $stage -Force | Out-Null
New-Item -ItemType Directory -Path $resultDir -Force | Out-Null
Copy-Item -Path (Join-Path $playerDir '*') -Destination $stage -Recurse -Force
Copy-Item -LiteralPath $buildExe -Destination (Join-Path $stage 'mpv.exe') -Force

function Invoke-Screenshot([string]$Name, [string[]]$ExtraArgs) {
    $pipeName = "mpv-cuda-pixel-$PID-$Name"
    $logName = "$Name.log"
    $shotName = "$Name.png"
    $args = @(
        '--no-config', '--load-scripts=no',
        '--vo=gpu-next', '--ao=null', '--audio=no',
        '--window-minimized=yes', '--osc=no', '--input-terminal=no',
        '--idle=no', '--keep-open=yes', '--pause=yes',
        '--screenshot-format=png', '--screenshot-high-bit-depth=yes',
        '--screenshot-tag-colorspace=no', '--dither-depth=no',
        '--deband=no', '--hdr-compute-peak=no',
        '--nvapi-power=off', '--msg-level=all=v,vo/gpu-next/cuda=trace',
        "--input-ipc-server=\\.\pipe\$pipeName",
        "--log-file=$logName"
    ) + $ExtraArgs + @('"' + $sample + '"')

    $process = Start-HiddenTestProcess -FilePath (Join-Path $stage 'mpv.exe') -WorkingDirectory $stage -Arguments $args
    $logPath = Join-Path $stage $logName
    $client = [System.IO.Pipes.NamedPipeClientStream]::new('.', $pipeName,
        [System.IO.Pipes.PipeDirection]::InOut,
        [System.IO.Pipes.PipeOptions]::Asynchronous)
    try {
        $client.Connect(15000)
        $writer = [System.IO.StreamWriter]::new($client)
        $writer.AutoFlush = $true

        $deadline = [DateTime]::UtcNow.AddSeconds(15)
        while ([DateTime]::UtcNow -lt $deadline) {
            if ((Test-Path -LiteralPath $logPath) -and
                (Get-Content -LiteralPath $logPath -Raw) -match 'first video frame after restart shown') {
                break
            }
            Start-Sleep -Milliseconds 100
        }
        if (-not (Test-Path -LiteralPath $logPath) -or
            (Get-Content -LiteralPath $logPath -Raw) -notmatch 'first video frame after restart shown') {
            throw "$Name did not reach video output before the deadline"
        }

        $reader = [System.IO.StreamReader]::new($client)
        $writer.WriteLine('{"command":["screenshot-to-file","' + $shotName + '","video"],"request_id":1}')
        $shotPath = Join-Path $stage $shotName
        $deadline = [DateTime]::UtcNow.AddSeconds(10)
        while ($true) {
            $remaining = [int][Math]::Max(0, ($deadline - [DateTime]::UtcNow).TotalMilliseconds)
            $line = $reader.ReadLineAsync()
            if (-not $line.Wait($remaining) -or -not $line.Result) {
                throw "$Name did not acknowledge the screenshot command"
            }
            $reply = $line.Result | ConvertFrom-Json
            if ($reply.request_id -eq 1) {
                if ($reply.error -ne 'success') { throw "$Name screenshot failed: $($reply.error)" }
                break
            }
        }
        $writer.WriteLine('{"command":["quit"]}')
        $writer.Dispose()
        $client.Dispose()
        if (-not $process.WaitForExit(10000)) {
            Stop-Process -Id $process.Id -Force
            throw "$Name did not exit after IPC quit"
        }
        if ($process.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $shotPath)) {
            throw "$Name failed: exit=$($process.ExitCode), screenshot=$([bool](Test-Path -LiteralPath $shotPath))"
        }
        $logText = Get-Content -LiteralPath $logPath -Raw
        if ($Name -eq 'd3d11_cuda') {
            if ($logText -notmatch 'Selected decoder: jpeg2000_nvjpeg\b' -or
                $logText -notmatch 'VO: \[gpu-next\][^\r\n]*cuda\[gbrp12\]' -or
                $logText -notmatch 'Calling cuGraphicsUnmapResources' -or
                $logText -match 'CUDA_ERROR_|Mapping hardware decoded surface failed') {
                throw 'CUDA screenshot lacks hardware decoding evidence'
            }
        } elseif ($logText -notmatch 'Selected decoder: jpeg2000\s+-' -or
                  $logText -match 'VO: \[gpu-next\][^\r\n]*cuda\[') {
            throw 'Software screenshot lacks native JPEG 2000 rendering evidence'
        }

        Copy-Item -LiteralPath $logPath -Destination (Join-Path $resultDir $logName) -Force
        Copy-Item -LiteralPath $shotPath -Destination (Join-Path $resultDir $shotName) -Force
        Write-Output "[PASS] $Name screenshot captured"
    }
    finally {
        if ($client) { $client.Dispose() }
        if ($process -and -not $process.HasExited) { Stop-Process -Id $process.Id -Force }
        if (Test-Path -LiteralPath $logPath) {
            Copy-Item -LiteralPath $logPath -Destination (Join-Path $resultDir $logName) -Force
        }
        $process.Dispose()
    }
}

try {
    Invoke-Screenshot 'd3d11_cuda' @(
        '--gpu-api=d3d11', '--hwdec=nvdec,d3d11va',
        '--hwdec-codecs=all', '--vd=jpeg2000_nvjpeg'
    )
    Invoke-Screenshot 'd3d11_software' @(
        '--gpu-api=d3d11', '--hwdec=no', '--vd=jpeg2000'
    )

    $cudaShot = Join-Path $resultDir 'd3d11_cuda.png'
    $swShot = Join-Path $resultDir 'd3d11_software.png'
    $cudaHash = (Get-FileHash -LiteralPath $cudaShot -Algorithm SHA256).Hash
    $swHash = (Get-FileHash -LiteralPath $swShot -Algorithm SHA256).Hash
    $sameBytes = $cudaHash -eq $swHash
    $ffmpeg = Join-Path $root 'install\bin\ffmpeg.exe'
    if (-not (Test-Path -LiteralPath $ffmpeg)) {
        $ffmpeg = 'C:\Program Files\FFmpeg\ffmpeg.exe'
    }
    if (-not (Test-Path -LiteralPath $ffmpeg)) {
        throw 'ffmpeg.exe is required for RGBA pixel comparison'
    }
    $cudaRaw = Join-Path $resultDir 'd3d11_cuda.rgba'
    $swRaw = Join-Path $resultDir 'd3d11_software.rgba'
    & $ffmpeg -v error -i $cudaShot -frames:v 1 -f rawvideo -pix_fmt rgba $cudaRaw -y
    if ($LASTEXITCODE -ne 0) { throw 'Could not convert CUDA screenshot to RGBA' }
    & $ffmpeg -v error -i $swShot -frames:v 1 -f rawvideo -pix_fmt rgba $swRaw -y
    if ($LASTEXITCODE -ne 0) { throw 'Could not convert software screenshot to RGBA' }
    $cudaPixels = [IO.File]::ReadAllBytes($cudaRaw)
    $swPixels = [IO.File]::ReadAllBytes($swRaw)
    $expectedBytes = 1998 * 1080 * 4
    if ($cudaPixels.Length -ne $expectedBytes -or $swPixels.Length -ne $expectedBytes) {
        throw "Screenshot pixel buffers differ in size: $($cudaPixels.Length) vs $($swPixels.Length)"
    }
    Add-Type -TypeDefinition @'
public static class PixelDelta {
    public static long[] Compute(byte[] a, byte[] b) {
        long max = 0, sum = 0, diff = 0;
        for (int i = 0; i < a.Length; i++) {
            int d = a[i] - b[i];
            if (d < 0) d = -d;
            if (d > max) max = d;
            sum += d;
            if (d != 0) diff++;
        }
        return new long[] { max, sum, diff };
    }
}
'@
    $stats = [PixelDelta]::Compute($cudaPixels, $swPixels)
    [long]$maxDelta = $stats[0]
    [long]$sumDelta = $stats[1]
    [long]$differentBytes = $stats[2]
    $meanDelta = [Math]::Round($sumDelta / [double]$cudaPixels.Length, 6)
    $withinOneLsb = $maxDelta -le 1
    $report = [PSCustomObject]@{
        test = 'T33 CUDA-D3D11 screenshot parity'
        cuda_sha256 = $cudaHash
        software_sha256 = $swHash
        byte_identical_png = $sameBytes
        rgba_bytes = $cudaPixels.Length
        max_abs_delta = $maxDelta
        mean_abs_delta = $meanDelta
        different_rgba_bytes = $differentBytes
        within_one_lsb = $withinOneLsb
        limitations = @(
            'This compares 8-bit RGBA output from the displayed first-frame PNG.',
            'It does not yet cover every supported pixel format, alpha, odd dimensions, or Vulkan.',
            'PNG container bytes can differ even when decoded pixel values are equivalent.'
        )
    }
    $report | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $resultDir 'latest.json') -Encoding UTF8
    if ($withinOneLsb) {
        Write-Output "T33 PASS: D3D11 CUDA/software pixel delta <= 1 LSB (max=$maxDelta, mean=$meanDelta). Report: $resultDir\latest.json"
        exit 0
    }
    Write-Output "T33 FAIL: D3D11 CUDA/software pixel delta exceeds 1 LSB; report: $resultDir\latest.json"
    exit 2
}
finally {
    if (Test-Path -LiteralPath $stage) {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
}
