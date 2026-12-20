param(
    [ValidateRange(30, 3600)][int]$Seconds = 300,
    [ValidateRange(1, 1024)][int]$MaxGrowthMiB = 128
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$ffmpeg = Join-Path $root 'install\bin\ffmpeg.exe'
$sample = Join-Path $root 'samples\jpeg2000\zc_10s\test_10s_gbrp12le.mkv'
$resultDir = Join-Path $root 'tests\results\jpeg2000_extended'
$counterPath = '\GPU Process Memory(*)\Dedicated Usage'
foreach ($file in @($ffmpeg, $sample)) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing fixture or runtime: $file" }
}
if (-not (Get-Counter -ListSet 'GPU Process Memory' -ErrorAction SilentlyContinue)) {
    Write-Output 'T46 SKIP: Windows GPU Process Memory counters are unavailable'
    exit 0
}
New-Item -ItemType Directory -Path $resultDir -Force | Out-Null
$progressLog = Join-Path $resultDir 't46-progress.log'
$decoderLog = Join-Path $resultDir 't46-decoder.log'
$arguments = @('-hide_banner', '-nostdin', '-nostats', '-v', 'verbose',
    '-stream_loop', '-1', '-re', '-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda',
    '-c:v', 'jpeg2000_nvjpeg', '-i', ('"' + $sample + '"'), '-map', '0:v:0',
    '-t', $Seconds, '-an', '-progress', 'pipe:1', '-f', 'null', '-')
$timer = [Diagnostics.Stopwatch]::StartNew()
$samples = [Collections.Generic.List[object]]::new()
$process = Start-Process -FilePath $ffmpeg -ArgumentList $arguments -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput $progressLog -RedirectStandardError $decoderLog
try {
    # Retain a native process handle before exit so Windows PowerShell can
    # retrieve the exit status even after the process has disappeared.
    $null = $process.Handle
    while (-not $process.HasExited) {
        if ($timer.Elapsed.TotalSeconds -gt $Seconds + 45) { throw 'T46 exceeded its playback deadline' }
        $reading = Get-Counter $counterPath -ErrorAction SilentlyContinue
        $instances = @($reading.CounterSamples | Where-Object {
            $_.InstanceName -like "pid_$($process.Id)_*" -and $_.Status -eq 0
        })
        if ($instances.Count) {
            $usage = ($instances | Measure-Object -Property CookedValue -Sum).Sum
            if ($usage -gt 0) {
                $samples.Add([pscustomobject]@{
                    seconds = [math]::Round($timer.Elapsed.TotalSeconds, 2)
                    dedicated_mib = [math]::Round($usage / 1MB, 3)
                })
            }
        }
        Start-Sleep -Seconds 2
    }
    $process.WaitForExit()
    if ($process.ExitCode -ne 0) { throw "FFmpeg exited with $($process.ExitCode)" }
    $progress = Get-Content -Raw -LiteralPath $progressLog
    $log = Get-Content -Raw -LiteralPath $decoderLog
    $frames = [regex]::Matches($progress, '(?m)^frame=(\d+)')
    if ($progress -notmatch '(?m)^progress=end\s*$' -or -not $frames.Count -or
        [int]$frames[$frames.Count - 1].Groups[1].Value -lt $Seconds * 23) {
        throw 'T46 decoded too few frames'
    }
    if ($log -notmatch 'using CUDA context supplied by FFmpeg hw device' -or $log -notmatch 'pixfmt:cuda') {
        throw 'T46 lacks actual CUDA hardware frame evidence'
    }
    $contexts = [regex]::Matches($log, '\[jpeg2000_nvjpeg @ ([^\]]+)\] nvjpeg2k: using CUDA context supplied by FFmpeg hw device')
    if (-not $contexts.Count) { throw 'T46 lacks an identified CUDA decoder instance' }
    foreach ($context in $contexts) {
        if ($log.Contains("[jpeg2000_nvjpeg @ $($context.Groups[1].Value)] nvjpeg2k: transfer counters:")) {
            throw 'T46 decoder used a system-memory transfer fallback'
        }
    }
    $warmup = [math]::Min(15, $Seconds / 3)
    $steady = @($samples | Where-Object seconds -ge $warmup)
    if ($steady.Count -lt 5) { throw 'T46 collected insufficient process-specific VRAM samples' }
    $stats = $steady | Measure-Object -Property dedicated_mib -Minimum -Maximum
    $growth = [math]::Round($stats.Maximum - $stats.Minimum, 3)
    $report = [pscustomobject]@{
        duration_seconds = $Seconds
        frames = [int]$frames[$frames.Count - 1].Groups[1].Value
        process_id = $process.Id
        counter = $counterPath
        warmup_seconds = $warmup
        minimum_mib = $stats.Minimum
        maximum_mib = $stats.Maximum
        vram_range_mib = $growth
        tolerance_mib = $MaxGrowthMiB
        samples = $samples.ToArray()
    }
    $report | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $resultDir 't46.json') -Encoding UTF8
    if ($growth -gt $MaxGrowthMiB) { throw "T46 dedicated VRAM range exceeded $MaxGrowthMiB MiB: $growth" }
    Write-Output "T46 PASS: $($report.frames) frames, dedicated VRAM $($stats.Minimum)-$($stats.Maximum) MiB, range $growth MiB"
} finally {
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    $process.Dispose()
}
exit 0
