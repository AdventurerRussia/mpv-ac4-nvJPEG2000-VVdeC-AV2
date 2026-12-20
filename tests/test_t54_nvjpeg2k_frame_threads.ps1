$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
. (Join-Path $root 'agent\env.ps1')

[Threading.Thread]::CurrentThread.CurrentCulture = [Globalization.CultureInfo]::InvariantCulture
[Threading.Thread]::CurrentThread.CurrentUICulture = [Globalization.CultureInfo]::InvariantCulture

$ffmpeg = Join-Path $root 'install\bin\ffmpeg.exe'
$sample = Join-Path $root 'samples\jpeg2000\test_4k_30s.mkv'
$outputRoot = Join-Path $PSScriptRoot 'results\nvjpeg2k_frame_threads'
$frames = 120
$warmups = 1
$runs = 5
$threadCounts = @(1, 2, 4, 6, 8)
$oldPath = $env:PATH

foreach ($path in @($ffmpeg, $sample)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "T54 required input is missing: $path"
    }
}
if (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll" -PathType Leaf)) {
    Write-Output 'T54 SKIP: NVIDIA CUDA driver is unavailable.'
    $global:LASTEXITCODE = 0
    return
}

New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
$env:PATH = (Join-Path $root 'install\bin') + ';' + $oldPath

function Invoke-T54Ffmpeg {
    param(
        [Parameter(Mandatory)][string]$Name,
        [Parameter(Mandatory)][string[]]$Arguments,
        [int]$TimeoutSeconds = 120
    )

    $stdout = Join-Path $outputRoot "$Name.out"
    $stderr = Join-Path $outputRoot "$Name.err"
    $process = Start-HiddenTestProcess -FilePath $ffmpeg -WorkingDirectory (Split-Path -Parent $ffmpeg) `
        -Arguments $Arguments -Stdout $stdout -Stderr $stderr
    $exitCode = Wait-TestExit $process $TimeoutSeconds
    if ($exitCode -ne 0) {
        throw "$Name failed with exit code $exitCode; see $stderr"
    }
    [pscustomobject]@{
        Stdout = Get-Content -Raw -LiteralPath $stdout
        Stderr = Get-Content -Raw -LiteralPath $stderr
    }
}

function Get-T54DecoderInstanceCount {
    param([Parameter(Mandatory)][string]$Log)

    $matches = [regex]::Matches($Log,
        '\[jpeg2000_nvjpeg @ ([^\]]+)\] nvjpeg2k: using CUDA context supplied by FFmpeg hw device')
    $ids = @($matches | ForEach-Object { $_.Groups[1].Value } | Select-Object -Unique)
    if (-not $ids.Count) {
        throw 'T54 found no active FFmpeg nvJPEG2000 decoder instance.'
    }
    foreach ($id in $ids) {
        $counterPattern = '\[jpeg2000_nvjpeg @ ' + [regex]::Escape($id) +
            '\] nvjpeg2k: transfer counters:'
        if ([regex]::IsMatch($Log, $counterPattern)) {
            throw "T54 detected decoder DtoH or CPU packing in CUDA context $id."
        }
    }
    return $ids.Count
}

$results = [Collections.Generic.List[object]]::new()
try {
    foreach ($threadCount in $threadCounts) {
        for ($warmup = 1; $warmup -le $warmups; $warmup++) {
            $arguments = @(
                '-hide_banner', '-loglevel', 'info', '-nostats',
                '-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda',
                '-threads:v', "$threadCount", '-stream_loop', '-1',
                '-c:v', 'jpeg2000_nvjpeg', '-i', ('"' + $sample + '"'),
                '-frames:v', "$frames", '-an', '-progress', 'pipe:1', '-f', 'null', 'NUL'
            )
            $warmupResult = Invoke-T54Ffmpeg -Name "warmup-t$threadCount-$warmup" -Arguments $arguments
            if ($warmupResult.Stdout -notmatch "(?m)^frame=\s*$frames\s*$" -or
                $warmupResult.Stdout -notmatch '(?m)^progress=end\s*$') {
                throw "T54 warmup at $threadCount threads did not decode exactly $frames frames."
            }
            $warmupInstances = Get-T54DecoderInstanceCount $warmupResult.Stderr
            if ($warmupInstances -ne $threadCount) {
                throw "T54 expected $threadCount decoder instances in warmup, observed $warmupInstances."
            }
        }
    }

    # Interleave and rotate modes to reduce clock, thermal, and background-load
    # bias between the thread-count measurements.
    for ($run = 1; $run -le $runs; $run++) {
        for ($modeOffset = 0; $modeOffset -lt $threadCounts.Count; $modeOffset++) {
            $modeIndex = ($modeOffset + $run - 1) % $threadCounts.Count
            $threadCount = $threadCounts[$modeIndex]
            $arguments = @(
                '-hide_banner', '-loglevel', 'info', '-nostats',
                '-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda',
                '-threads:v', "$threadCount", '-stream_loop', '-1',
                '-c:v', 'jpeg2000_nvjpeg', '-i', ('"' + $sample + '"'),
                '-frames:v', "$frames", '-an', '-progress', 'pipe:1', '-f', 'null', 'NUL'
            )
            $timer = [Diagnostics.Stopwatch]::StartNew()
            $result = Invoke-T54Ffmpeg -Name "measured-t$threadCount-$run" -Arguments $arguments
            $timer.Stop()
            if ($result.Stdout -notmatch "(?m)^frame=\s*$frames\s*$" -or
                $result.Stdout -notmatch '(?m)^progress=end\s*$') {
                throw "T54 run at $threadCount threads did not decode exactly $frames frames."
            }
            $instanceCount = Get-T54DecoderInstanceCount $result.Stderr
            if ($instanceCount -ne $threadCount) {
                throw "T54 expected $threadCount decoder instances, observed $instanceCount."
            }
            $wallSeconds = $timer.Elapsed.TotalSeconds
            $results.Add([pscustomobject]@{
                Threads = $threadCount
                Run = $run
                Frames = $frames
                WallSeconds = [math]::Round($wallSeconds, 4)
                FPS = [math]::Round($frames / $wallSeconds, 3)
                ActiveDecoderInstances = $instanceCount
                ZeroCopy = $true
            })
            Write-Output "T54 measurement threads=$threadCount run=$run fps=$([math]::Round($frames / $wallSeconds, 3)) decoder_instances=$instanceCount zero_copy=True"
        }
    }

    $referenceArguments = @(
        '-hide_banner', '-loglevel', 'error', '-threads:v', '1', '-c:v', 'jpeg2000_nvjpeg',
        '-i', ('"' + $sample + '"'), '-frames:v', '6', '-an', '-pix_fmt', 'gbrp',
        '-f', 'framehash', '-hash', 'sha256', '-'
    )
    $reference = Invoke-T54Ffmpeg -Name 'hash-reference-system' -Arguments $referenceArguments
    $referenceHashes = @($reference.Stdout -split "`r?`n" | Where-Object { $_ -match '^\s*\d+,' })
    if ($referenceHashes.Count -ne 6) {
        throw "T54 system-memory reference returned $($referenceHashes.Count) hashes instead of 6."
    }

    foreach ($threadCount in $threadCounts) {
        $hashArguments = @(
            '-hide_banner', '-loglevel', 'info', '-threads:v', "$threadCount",
            '-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda', '-c:v', 'jpeg2000_nvjpeg',
            '-i', ('"' + $sample + '"'), '-frames:v', '6', '-an',
            '-vf', 'hwdownload,format=gbrp', '-pix_fmt', 'gbrp',
            '-f', 'framehash', '-hash', 'sha256', '-'
        )
        $candidate = Invoke-T54Ffmpeg -Name "hash-cuda-t$threadCount" -Arguments $hashArguments
        $candidateHashes = @($candidate.Stdout -split "`r?`n" | Where-Object { $_ -match '^\s*\d+,' })
        if ($candidateHashes.Count -ne 6 -or ($candidateHashes -join "`n") -ne ($referenceHashes -join "`n")) {
            throw "T54 CUDA frame hashes differ from the system-memory reference at $threadCount threads."
        }
        $instanceCount = Get-T54DecoderInstanceCount $candidate.Stderr
        if ($instanceCount -ne $threadCount) {
            throw "T54 hash run expected $threadCount decoder instances, observed $instanceCount."
        }
        Write-Output "T54 frame hash parity threads=$threadCount PASS"
    }

    $csvPath = Join-Path $outputRoot 'latest.csv'
    $jsonPath = Join-Path $outputRoot 'latest.json'
    $results | Export-Csv -LiteralPath $csvPath -Encoding UTF8
    $baseline = $null
    $summary = foreach ($threadCount in $threadCounts) {
        $values = @($results | Where-Object Threads -eq $threadCount | Select-Object -ExpandProperty FPS | Sort-Object)
        $median = if ($values.Count % 2) {
            $values[[int][math]::Floor($values.Count / 2)]
        } else {
            [math]::Round(($values[$values.Count / 2 - 1] + $values[$values.Count / 2]) / 2, 3)
        }
        if ($threadCount -eq 1) { $baseline = $median }
        [pscustomobject]@{
            Threads = $threadCount
            MeasuredFPS = $values
            MedianFPS = $median
            MinFPS = $values[0]
            MaxFPS = $values[-1]
            SpeedupPercent = $null
            ActiveDecoderInstances = $threadCount
            ZeroCopy = $true
        }
    }
    foreach ($entry in $summary) {
        $entry.SpeedupPercent = [math]::Round(($entry.MedianFPS / $baseline - 1) * 100, 1)
    }
    $report = [pscustomobject]@{
        Test = 'T54'
        CapturedAt = [DateTimeOffset]::Now.ToString('o')
        Input = $sample
        FramesPerRun = $frames
        Repetitions = $runs
        WarmupsPerThreadCount = $warmups
        Results = @($summary)
    }
    $report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $jsonPath -Encoding UTF8
    $summary | Format-Table Threads,MedianFPS,MinFPS,MaxFPS,SpeedupPercent,ActiveDecoderInstances,ZeroCopy -AutoSize | Out-String | Write-Output
    Write-Output 'T54 PASS: 4K GPU decode, frame hashes match, and decoder zero-copy held for 1/2/4/6/8 threads.'
    Write-Output "T54 report: $jsonPath"
    $global:LASTEXITCODE = 0
}
finally {
    $env:PATH = $oldPath
}
