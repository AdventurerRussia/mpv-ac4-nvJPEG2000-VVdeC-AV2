param(
    [Parameter(Mandatory = $true)]
    [string]$StageRoot,
    [Parameter(Mandatory = $true)]
    [string]$InputPath,
    [ValidateRange(1, 1000000)]
    [int]$Frames = 240,
    [ValidateRange(0, 100)]
    [int]$Warmups = 2,
    [ValidateRange(1, 100)]
    [int]$Runs = 7
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot '..\tests\test_process.ps1')
[System.Threading.Thread]::CurrentThread.CurrentCulture = [Globalization.CultureInfo]::InvariantCulture
[System.Threading.Thread]::CurrentThread.CurrentUICulture = [Globalization.CultureInfo]::InvariantCulture

function Invoke-BenchmarkVariant {
    param(
        [string]$VariantName,
        [string]$VariantStage
    )

    $ffmpegPath = Join-Path $VariantStage "ffmpeg.exe"
    if (-not (Test-Path -LiteralPath $ffmpegPath)) {
        throw "Missing benchmark executable: $ffmpegPath"
    }

    $oldPath = $env:PATH
    $env:PATH = "$VariantStage;$oldPath"
    try {
        for ($warmup = 1; $warmup -le $Warmups; $warmup++) {
            $warmupOut = Join-Path $VariantStage "warmup-$warmup.out"
            $warmupErr = Join-Path $VariantStage "warmup-$warmup.err"
            $warmupArgs = @(
                "-hide_banner", "-loglevel", "info", "-nostats", "-benchmark",
                "-threads", "1", "-stream_loop", "-1", "-c:v", "jpeg2000_nvjpeg", "-i", ('"' + $InputPath + '"'),
                "-frames:v", "$Frames", "-an", "-progress", "pipe:1", "-f", "null", "NUL"
            )
            $warmupProcess = Start-HiddenTestProcess -FilePath $ffmpegPath -WorkingDirectory $VariantStage -Arguments $warmupArgs -Stdout $warmupOut -Stderr $warmupErr
            $exitCode = Wait-TestExit $warmupProcess ([int][Math]::Max(120, $Frames))
            if ($exitCode -ne 0) {
                throw "$VariantName warmup $warmup failed with exit code $exitCode"
            }
            $progress = Get-Content -LiteralPath $warmupOut -Raw
            if ($progress -notmatch "(?m)^frame=$Frames\s*$" -or $progress -notmatch '(?m)^progress=end\s*$') {
                throw "$VariantName warmup $warmup did not decode $Frames frames"
            }
        }

        for ($run = 1; $run -le $Runs; $run++) {
            $stdoutPath = Join-Path $VariantStage "run-$run.out"
            $stderrPath = Join-Path $VariantStage "run-$run.err"
            $arguments = @(
                "-hide_banner", "-loglevel", "info", "-nostats", "-benchmark",
                "-threads", "1", "-stream_loop", "-1", "-c:v", "jpeg2000_nvjpeg", "-i", ('"' + $InputPath + '"'),
                "-frames:v", "$Frames", "-an", "-progress", "pipe:1", "-f", "null", "NUL"
            )
            $timer = [System.Diagnostics.Stopwatch]::StartNew()
            $process = Start-HiddenTestProcess -FilePath $ffmpegPath -WorkingDirectory $VariantStage -Arguments $arguments -Stdout $stdoutPath -Stderr $stderrPath
            $exitCode = Wait-TestExit $process ([int][Math]::Max(120, $Frames))
            $timer.Stop()
            if ($exitCode -ne 0) {
                throw "$VariantName run $run failed with exit code $exitCode"
            }
            $progress = Get-Content -LiteralPath $stdoutPath -Raw
            if ($progress -notmatch "(?m)^frame=$Frames\s*$" -or $progress -notmatch '(?m)^progress=end\s*$') {
                throw "$VariantName run $run did not decode $Frames frames"
            }

            $wallSeconds = $timer.Elapsed.TotalSeconds
            [PSCustomObject]@{
                Variant = $VariantName
                Run = $run
                Frames = $Frames
                WallSeconds = [math]::Round($wallSeconds, 4)
                FPS = [math]::Round($Frames / $wallSeconds, 3)
                FFmpegBenchmark = ((Get-Content -LiteralPath $stderrPath) | Where-Object { $_ -match "bench:" }) -join " | "
            }
        }
    }
    finally {
        $env:PATH = $oldPath
    }
}

Write-Output "variant,run,frames,wall_seconds,fps,ffmpeg_benchmark"
Invoke-BenchmarkVariant -VariantName "scalar-control" -VariantStage (Join-Path $StageRoot "scalar") |
    ForEach-Object { '{0},{1},{2},{3},{4},"{5}"' -f $_.Variant, $_.Run, $_.Frames, $_.WallSeconds, $_.FPS, $_.FFmpegBenchmark }
Invoke-BenchmarkVariant -VariantName "simd" -VariantStage (Join-Path $StageRoot "simd") |
    ForEach-Object { '{0},{1},{2},{3},{4},"{5}"' -f $_.Variant, $_.Run, $_.Frames, $_.WallSeconds, $_.FPS, $_.FFmpegBenchmark }
