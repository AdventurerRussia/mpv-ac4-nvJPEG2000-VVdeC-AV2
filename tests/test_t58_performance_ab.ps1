param(
    [ValidatePattern('^\d+\.\d+\.\d+$')][string]$BaselineVersion = '2.8.0',
    [ValidatePattern('^\d+\.\d+\.\d+$')][string]$CandidateVersion = '2.9.0',
    [string]$InputPath = '',
    [string]$BaselineArchive = '',
    [string]$CandidateRuntime = 'R:\MPV PLAYER AC-4',
    [string]$ResultRoot = '',
    [ValidateRange(1, 100000)][int]$Frames = 480,
    [ValidateRange(1, 20)][int]$Runs = 5,
    [ValidateRange(1, 64)][int]$PlayerThreads = 4
)

$ErrorActionPreference = 'Stop'
[Threading.Thread]::CurrentThread.CurrentCulture = [Globalization.CultureInfo]::InvariantCulture
[Threading.Thread]::CurrentThread.CurrentUICulture = [Globalization.CultureInfo]::InvariantCulture
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
. (Join-Path $root 'agent\env.ps1')
. (Join-Path $PSScriptRoot 'test_process.ps1')

if (-not $InputPath) {
    # Default T58 fixture: M:\Торенты\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv
    $torrentsDir = -join @([char]0x0422,[char]0x043E,[char]0x0440,[char]0x0435,[char]0x043D,[char]0x0442,[char]0x044B)
    $InputPath = "M:\$torrentsDir\.SP\[SOFCJ-Raws] Tenshi no Tamago [DCP 1998x1080 JPEG2000 PCM].mkv"
}
if (-not $BaselineArchive) {
    $BaselineArchive = "R:\release_assets\MPV-AC4-nvJPEG2000-Windows-$BaselineVersion-x64.zip"
}
if (-not $ResultRoot) {
    $ResultRoot = Join-Path $root "tests\results\jpeg2000_performance\$BaselineVersion-vs-$CandidateVersion"
}
$resultRootFull = [IO.Path]::GetFullPath($ResultRoot)
$tempRoot = [IO.Path]::GetFullPath('R:\tmp')
$stageRoot = Join-Path $tempRoot ('jpeg2000-t58-baseline-' + [guid]::NewGuid().ToString('N'))
$baselineRuntime = Join-Path $stageRoot 'MPV-AC4-nvJPEG2000-Windows-x64'
$variants = @(
    [pscustomobject]@{ Name = $BaselineVersion; Runtime = $baselineRuntime },
    [pscustomobject]@{ Name = $CandidateVersion; Runtime = [IO.Path]::GetFullPath($CandidateRuntime) }
)
$threadCases = @(
    [pscustomobject]@{ Name = 't1'; Value = '1' },
    [pscustomobject]@{ Name = 't2'; Value = '2' },
    [pscustomobject]@{ Name = 't4'; Value = '4' },
    [pscustomobject]@{ Name = 't8'; Value = '8' },
    [pscustomobject]@{ Name = 'auto'; Value = '0' }
)
$outputModes = @(
    [pscustomobject]@{ Name = 'system'; Cuda = $false },
    [pscustomobject]@{ Name = 'cuda'; Cuda = $true }
)
$decoderRows = [Collections.Generic.List[object]]::new()
$playerRows = [Collections.Generic.List[object]]::new()
$stageExtracted = $false
$testComplete = $false
$savedPath = $env:PATH
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"

function New-T58FfmpegArguments {
    param(
        [string]$SourcePath,
        [int]$FrameCount,
        [string]$ThreadValue,
        [bool]$CudaOutput,
        [string]$LogLevel
    )
    $arguments = @('-hide_banner', '-loglevel', $LogLevel, '-nostats', '-benchmark')
    if ($CudaOutput) { $arguments += @('-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda') }
    if ($ThreadValue -ne '') { $arguments += @('-threads:v', $ThreadValue) }
    $arguments += @('-c:v', 'jpeg2000_nvjpeg', '-i', ('"' + $SourcePath + '"'),
        '-frames:v', "$FrameCount", '-an', '-progress', 'pipe:1', '-f', 'null', 'NUL')
    return ,$arguments
}

function Invoke-T58Ffmpeg {
    param(
        $Variant,
        [string]$OutputName,
        [bool]$CudaOutput,
        [string]$ThreadName,
        [string]$ThreadValue,
        [string]$Phase,
        [int]$RunNumber,
        [int]$FrameCount = $Frames,
        [string]$LogLevel = 'info'
    )
    $stem = 't58_{0}_{1}_{2}_{3}_r{4}' -f $Phase, $Variant.Name, $OutputName, $ThreadName, $RunNumber
    $stdoutPath = Join-Path $resultRootFull "$stem.out"
    $stderrPath = Join-Path $resultRootFull "$stem.err"
    $arguments = New-T58FfmpegArguments -SourcePath $InputPath -FrameCount $FrameCount `
        -ThreadValue $ThreadValue -CudaOutput $CudaOutput -LogLevel $LogLevel
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $process = Start-HiddenTestProcess -FilePath (Join-Path $Variant.Runtime 'ffmpeg.exe') `
        -WorkingDirectory $Variant.Runtime -Arguments $arguments -Stdout $stdoutPath -Stderr $stderrPath
    $exitCode = Wait-TestExit $process 240
    $timer.Stop()
    $stdout = Get-Content -Raw -LiteralPath $stdoutPath
    $stderr = Get-Content -Raw -LiteralPath $stderrPath
    if ($exitCode -ne 0) { throw "T58 $($Variant.Name) $OutputName $ThreadName $Phase run $RunNumber exited $exitCode. See $stderrPath" }
    if ($stdout -notmatch "(?m)^frame=\s*$FrameCount\s*$" -or $stdout -notmatch '(?m)^progress=end\s*$') {
        throw "T58 $($Variant.Name) $OutputName $ThreadName $Phase run $RunNumber did not decode exactly $FrameCount frames. See $stdoutPath"
    }
    if ($stderr -match '(?im)(error while decoding|failed to load|could not load|no such file or directory|cannot open shared object|error opening)') {
        throw "T58 $($Variant.Name) $OutputName $ThreadName $Phase run $RunNumber logged a decode or DLL error. See $stderrPath"
    }
    $benchLine = @($stderr -split "`r?`n" | Where-Object { $_ -match 'bench: utime=' }) | Select-Object -Last 1
    $benchMatch = [regex]::Match([string]$benchLine, 'rtime=([0-9.]+)s')
    if (-not $benchMatch.Success) { throw "T58 has no valid FFmpeg rtime measurement in $stderrPath" }
    $realTime = [double]::Parse($benchMatch.Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture)
    if ($realTime -le 0) { throw "T58 has an invalid FFmpeg rtime measurement in $stderrPath" }
    $wallSeconds = $timer.Elapsed.TotalSeconds
    $record = [pscustomobject]@{
        Phase = $Phase; Variant = $Variant.Name; Output = $OutputName
        ThreadMode = $ThreadName; ThreadValue = $ThreadValue; Run = $RunNumber
        Frames = $FrameCount; ExitCode = $exitCode
        FfmpegRealSeconds = [math]::Round($realTime, 4)
        FfmpegFps = [math]::Round($FrameCount / $realTime, 3)
        WallSeconds = [math]::Round($wallSeconds, 4)
        WallFps = [math]::Round($FrameCount / $wallSeconds, 3)
        StdoutLog = $stdoutPath; StderrLog = $stderrPath
    }
    Write-Host ("T58 {0} {1} {2} {3} run {4}: {5} FPS" -f `
        $Variant.Name,$OutputName,$ThreadName,$Phase,$RunNumber,$record.FfmpegFps)
    return $record
}

function Invoke-T58Mpv {
    param($Variant,[string]$Phase,[int]$RunNumber)
    $mpv = Join-Path $Variant.Runtime 'mpv.exe'
    $logName = "t58_mpv_$Phase-$($Variant.Name)-r$RunNumber.log"
    $runtimeLog = Join-Path $Variant.Runtime $logName
    $savedLog = Join-Path $resultRootFull $logName
    $stdoutPath = Join-Path $resultRootFull "$logName.out"
    $stderrPath = Join-Path $resultRootFull "$logName.err"
    $arguments = @(
        '--no-config', '--load-scripts=no', '--vo=gpu-next', '--gpu-api=d3d11', '--gpu-context=d3d11',
        '--hwdec=nvdec', '--hwdec-codecs=all', '--vd=jpeg2000_nvjpeg',
        "--vd-lavc-threads=$PlayerThreads", '--no-audio', '--ao=null',
        '--window-minimized=yes', '--osc=no', '--input-terminal=no', '--keep-open=no', '--idle=no',
        '--untimed', '--end=10', '--msg-level=all=v', "--log-file=$logName",
        ('"' + $InputPath + '"')
    )
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $process = Start-HiddenTestProcess -FilePath $mpv -WorkingDirectory $Variant.Runtime `
        -Arguments $arguments -Stdout $stdoutPath -Stderr $stderrPath
    $exitCode = Wait-TestExit $process 120
    $timer.Stop()
    if (-not (Test-Path -LiteralPath $runtimeLog -PathType Leaf)) {
        throw "T58 mpv $($Variant.Name) $Phase run $RunNumber exited $exitCode without a runtime log."
    }
    Copy-Item -LiteralPath $runtimeLog -Destination $savedLog -Force
    $logText = Get-Content -Raw -LiteralPath $runtimeLog
    if ($exitCode -ne 0 -or
        $logText -notmatch 'Selected decoder: jpeg2000_nvjpeg\s+-' -or
        $logText -notmatch 'Using hardware decoding \(nvdec\)' -or
        $logText -notmatch 'VO: \[gpu-next\] 1998x1080 cuda\[xyz12\]\s' -or
        $logText -notmatch 'first video frame after restart shown' -or
        $logText -notmatch 'finished playback, success' -or
        $logText -match 'Error while decoding|Error decoding|\[e\]\[ffmpeg/video\]|Unsupported format') {
        throw "T58 mpv $($Variant.Name) $Phase run $RunNumber did not complete the CUDA/D3D11 path. See $savedLog"
    }
    $wallSeconds = $timer.Elapsed.TotalSeconds
    $record = [pscustomobject]@{
        Phase = $Phase; Variant = $Variant.Name; SegmentSeconds = 10
        DecoderThreads = $PlayerThreads; Run = $RunNumber; ExitCode = $exitCode
        WallSeconds = [math]::Round($wallSeconds, 4)
        SegmentSpeed = [math]::Round(10 / $wallSeconds, 3)
        PlayerLog = $savedLog; StdoutLog = $stdoutPath; StderrLog = $stderrPath
    }
    Write-Host ("T58 mpv {0} {1} run {2}: {3}x realtime" -f `
        $Variant.Name,$Phase,$RunNumber,$record.SegmentSpeed)
    return $record
}

try {
    if (-not (Test-Path -LiteralPath 'R:\agent\env.ps1' -PathType Leaf)) { throw 'T58 requires the mounted R: project environment.' }
    if (-not (Test-Path -LiteralPath $InputPath -PathType Leaf)) { throw "T58 input video is missing: $InputPath" }
    if (-not (Test-Path -LiteralPath $BaselineArchive -PathType Leaf)) { throw "T58 baseline archive is missing: $BaselineArchive" }
    if (-not (Test-Path -LiteralPath $CandidateRuntime -PathType Container)) { throw "T58 candidate runtime is missing: $CandidateRuntime" }
    if (-not (Test-Path -LiteralPath (Join-Path $env:SystemRoot 'System32\nvcuda.dll') -PathType Leaf)) {
        Write-Output 'T58 SKIP: NVIDIA CUDA driver is unavailable.'
        $global:LASTEXITCODE = 0
        return
    }
    New-Item -ItemType Directory -Path $resultRootFull -Force | Out-Null
    $stageFull = [IO.Path]::GetFullPath($stageRoot)
    if (-not $stageFull.StartsWith(($tempRoot.TrimEnd('\') + '\'), [StringComparison]::OrdinalIgnoreCase)) {
        throw "T58 refusing to stage the baseline outside R:\tmp: $stageFull"
    }
    New-Item -ItemType Directory -Path $stageFull | Out-Null
    $sevenZip = 'C:\Program Files\7-Zip\7z.exe'
    if (-not (Test-Path -LiteralPath $sevenZip -PathType Leaf)) { throw "T58 requires 7-Zip: $sevenZip" }
    & $sevenZip x ([IO.Path]::GetFullPath($BaselineArchive)) "-o$stageFull" '-y' '-bsp0' | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "T58 baseline extraction failed with 7-Zip exit code $LASTEXITCODE" }
    $stageExtracted = $true

    $dllCounts = @{}
    foreach ($variant in $variants) {
        foreach ($file in @('ffmpeg.exe','ffprobe.exe','mpv.exe','avcodec-63.dll','avformat-63.dll','avutil-61.dll','nvjpeg2k_0.dll')) {
            $required = Join-Path $variant.Runtime $file
            if (-not (Test-Path -LiteralPath $required -PathType Leaf)) { throw "T58 runtime dependency is missing: $required" }
        }
        $dllCounts[$variant.Name] = @(Get-ChildItem -LiteralPath $variant.Runtime -File -Filter '*.dll').Count
        if ($dllCounts[$variant.Name] -lt 20) { throw "T58 found only $($dllCounts[$variant.Name]) DLLs beside $($variant.Name)." }
    }

    $gpu = ''
    $smi = Get-Command 'nvidia-smi.exe' -ErrorAction SilentlyContinue
    if ($smi) { $gpu = (& $smi.Source '--query-gpu=name,driver_version' '--format=csv,noheader' 2>$null | Select-Object -First 1) }
    $versionRecords = @()
    foreach ($variant in $variants) {
        foreach ($toolName in @('ffmpeg','mpv')) {
            $out = Join-Path $resultRootFull "t58-$($variant.Name)-$toolName-version.out"
            $err = Join-Path $resultRootFull "t58-$($variant.Name)-$toolName-version.err"
            $exe = Join-Path $variant.Runtime "$toolName.exe"
            $process = Start-HiddenTestProcess -FilePath $exe -WorkingDirectory $variant.Runtime `
                -Arguments @($(if ($toolName -eq 'ffmpeg') { '-version' } else { '--version' })) -Stdout $out -Stderr $err
            if ((Wait-TestExit $process 20) -ne 0) { throw "T58 could not read $toolName version for $($variant.Name)." }
            $firstLine = ((Get-Content -Raw $out) -split "`r?`n")[0]
            $versionRecords += [pscustomobject]@{ Variant = $variant.Name; Tool = $toolName; Version = $firstLine }
        }
    }

    foreach ($mode in $outputModes) {
        foreach ($variant in $variants) {
            $smoke = Invoke-T58Ffmpeg -Variant $variant -OutputName $mode.Name -CudaOutput $mode.Cuda `
                -ThreadName 't4' -ThreadValue '4' -Phase 'smoke' -RunNumber 1 -FrameCount 8 -LogLevel 'debug'
            $smokeLog = Get-Content -Raw -LiteralPath $smoke.StderrLog
            if ($mode.Cuda -and $smokeLog -notmatch 'nvjpeg2k: using CUDA frame planes') {
                throw "T58 $($variant.Name) did not confirm CUDA output frames."
            }
            if (-not $mode.Cuda -and $smokeLog -notmatch 'nvjpeg2k: transfer counters:.*DtoH calls=[1-9]') {
                throw "T58 $($variant.Name) did not confirm system-memory output."
            }
            $decoderRows.Add($smoke)
        }
    }
    foreach ($mode in $outputModes) {
        foreach ($variant in $variants) {
            $decoderRows.Add((Invoke-T58Ffmpeg -Variant $variant -OutputName $mode.Name -CudaOutput $mode.Cuda `
                -ThreadName 'auto' -ThreadValue '0' -Phase 'warmup' -RunNumber 1))
        }
    }
    foreach ($mode in $outputModes) {
        foreach ($thread in $threadCases) {
            for ($runNumber = 1; $runNumber -le $Runs; $runNumber++) {
                $order = if ($runNumber % 2 -eq 1) { @($variants[0],$variants[1]) } else { @($variants[1],$variants[0]) }
                foreach ($variant in $order) {
                    $decoderRows.Add((Invoke-T58Ffmpeg -Variant $variant -OutputName $mode.Name -CudaOutput $mode.Cuda `
                        -ThreadName $thread.Name -ThreadValue $thread.Value -Phase 'measure' -RunNumber $runNumber))
                }
            }
        }
    }

    $decoderSummary = [Collections.Generic.List[object]]::new()
    foreach ($mode in $outputModes) {
        foreach ($thread in $threadCases) {
            $baselineValues = @($decoderRows | Where-Object { $_.Phase -eq 'measure' -and $_.Variant -eq $BaselineVersion -and $_.Output -eq $mode.Name -and $_.ThreadMode -eq $thread.Name } | Sort-Object FfmpegFps | Select-Object -ExpandProperty FfmpegFps)
            $candidateValues = @($decoderRows | Where-Object { $_.Phase -eq 'measure' -and $_.Variant -eq $CandidateVersion -and $_.Output -eq $mode.Name -and $_.ThreadMode -eq $thread.Name } | Sort-Object FfmpegFps | Select-Object -ExpandProperty FfmpegFps)
            if ($baselineValues.Count -ne $Runs -or $candidateValues.Count -ne $Runs) { throw "T58 is missing $($mode.Name) $($thread.Name) samples." }
            $baseMedian = [double]$baselineValues[[int][math]::Floor($baselineValues.Count/2)]
            $candidateMedian = [double]$candidateValues[[int][math]::Floor($candidateValues.Count/2)]
            $decoderSummary.Add([pscustomobject]@{
                Output = $mode.Name; ThreadMode = $thread.Name; Frames = $Frames; RunsPerVersion = $Runs
                BaselineMedianFps = $baseMedian; BaselineMinFps = [double]($baselineValues | Measure-Object -Minimum).Minimum
                BaselineMaxFps = [double]($baselineValues | Measure-Object -Maximum).Maximum
                CandidateMedianFps = $candidateMedian; CandidateMinFps = [double]($candidateValues | Measure-Object -Minimum).Minimum
                CandidateMaxFps = [double]($candidateValues | Measure-Object -Maximum).Maximum
                ChangePercent = [math]::Round((($candidateMedian/$baseMedian)-1)*100,2)
                Speedup = [math]::Round(($candidateMedian/$baseMedian),3)
            })
        }
    }

    foreach ($variant in $variants) {
        $playerRows.Add((Invoke-T58Mpv -Variant $variant -Phase 'warmup' -RunNumber 1))
    }
    for ($runNumber = 1; $runNumber -le $Runs; $runNumber++) {
        $order = if ($runNumber % 2 -eq 1) { @($variants[0],$variants[1]) } else { @($variants[1],$variants[0]) }
        foreach ($variant in $order) { $playerRows.Add((Invoke-T58Mpv -Variant $variant -Phase 'measure' -RunNumber $runNumber)) }
    }
    $playerBaseValues = @($playerRows | Where-Object { $_.Phase -eq 'measure' -and $_.Variant -eq $BaselineVersion } | Sort-Object SegmentSpeed | Select-Object -ExpandProperty SegmentSpeed)
    $playerCandidateValues = @($playerRows | Where-Object { $_.Phase -eq 'measure' -and $_.Variant -eq $CandidateVersion } | Sort-Object SegmentSpeed | Select-Object -ExpandProperty SegmentSpeed)
    if ($playerBaseValues.Count -ne $Runs -or $playerCandidateValues.Count -ne $Runs) { throw 'T58 is missing mpv CUDA/D3D11 samples.' }
    $playerBaseMedian = [double]$playerBaseValues[[int][math]::Floor($playerBaseValues.Count/2)]
    $playerCandidateMedian = [double]$playerCandidateValues[[int][math]::Floor($playerCandidateValues.Count/2)]
    $playerSummary = [pscustomobject]@{
        BaselineMedianSpeed = $playerBaseMedian; BaselineMinSpeed = [double]($playerBaseValues | Measure-Object -Minimum).Minimum
        BaselineMaxSpeed = [double]($playerBaseValues | Measure-Object -Maximum).Maximum
        CandidateMedianSpeed = $playerCandidateMedian; CandidateMinSpeed = [double]($playerCandidateValues | Measure-Object -Minimum).Minimum
        CandidateMaxSpeed = [double]($playerCandidateValues | Measure-Object -Maximum).Maximum
        ChangePercent = [math]::Round((($playerCandidateMedian/$playerBaseMedian)-1)*100,2)
        Speedup = [math]::Round(($playerCandidateMedian/$playerBaseMedian),3)
    }

    $report = [pscustomobject]@{
        Test = 'T58 JPEG 2000 performance A/B'
        CapturedAt = [DateTimeOffset]::Now.ToString('o')
        Input = $InputPath; Gpu = $gpu; FramesPerRun = $Frames; RunsPerConfiguration = $Runs
        BaselineVersion = $BaselineVersion; CandidateVersion = $CandidateVersion
        BaselineArchive = [IO.Path]::GetFullPath($BaselineArchive)
        CandidateRuntime = [IO.Path]::GetFullPath($CandidateRuntime)
        RuntimeDllCounts = $dllCounts; ToolVersions = $versionRecords
        DecoderMeasurements = @($decoderRows); DecoderSummary = @($decoderSummary)
        PlayerMeasurements = @($playerRows); PlayerSummary = $playerSummary
    }
    $report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $resultRootFull 'results.json') -Encoding UTF8
    @($decoderRows | Where-Object Phase -eq 'measure') | Export-Csv -LiteralPath (Join-Path $resultRootFull 'decoder-runs.csv') -Encoding UTF8
    @($playerRows | Where-Object Phase -eq 'measure') | Export-Csv -LiteralPath (Join-Path $resultRootFull 'player-runs.csv') -Encoding UTF8

    $markdown = [Collections.Generic.List[string]]::new()
    $markdown.Add("# JPEG 2000 performance: $BaselineVersion vs $CandidateVersion")
    $markdown.Add('')
    $markdown.Add("- Input: ``$InputPath``")
    $markdown.Add("- GPU: $gpu")
    $markdown.Add("- Decoder throughput is median FFmpeg `-benchmark` FPS over $Runs runs of $Frames frames; ranges show min-to-max.")
    $markdown.Add('- System output writes frames to host memory; CUDA output uses CUDA hardware frames.')
    $markdown.Add('- Both releases were run beside their complete runtime DLL sets. Each runtime passed system-memory, CUDA, and mpv CUDA/D3D11 smoke checks.')
    $markdown.Add('')
    $markdown.Add("| Output | Threads | $BaselineVersion FPS (range) | $CandidateVersion FPS (range) | Change | Speedup |")
    $markdown.Add('|---|---:|---:|---:|---:|---:|')
    foreach ($row in $decoderSummary) {
        $outName = if ($row.Output -eq 'system') { 'System memory' } else { 'CUDA' }
        $threadLabel = if ($row.ThreadMode -eq 'auto') { 'Auto' } else { $row.ThreadMode.Substring(1) }
        $baseText = '{0:N3} ({1:N3}-{2:N3})' -f $row.BaselineMedianFps,$row.BaselineMinFps,$row.BaselineMaxFps
        $candidateText = '{0:N3} ({1:N3}-{2:N3})' -f $row.CandidateMedianFps,$row.CandidateMinFps,$row.CandidateMaxFps
        $changeText = $row.ChangePercent.ToString('+0.00;-0.00;0.00',[Globalization.CultureInfo]::InvariantCulture) + '%'
        $markdown.Add("| $outName | $threadLabel | $baseText | $candidateText | $changeText | $($row.Speedup.ToString('N3',[Globalization.CultureInfo]::InvariantCulture))x |")
    }
    $markdown.Add('')
    $markdown.Add('## mpv CUDA/D3D11 playback')
    $markdown.Add('')
    $markdown.Add("Each row below is the median throughput for the first 10 seconds of video played without real-time pacing, using $PlayerThreads decoder threads.")
    $basePlayerText = '{0:N3}x ({1:N3}-{2:N3}x)' -f $playerSummary.BaselineMedianSpeed,$playerSummary.BaselineMinSpeed,$playerSummary.BaselineMaxSpeed
    $candidatePlayerText = '{0:N3}x ({1:N3}-{2:N3}x)' -f $playerSummary.CandidateMedianSpeed,$playerSummary.CandidateMinSpeed,$playerSummary.CandidateMaxSpeed
    $playerChangeText = $playerSummary.ChangePercent.ToString('+0.00;-0.00;0.00',[Globalization.CultureInfo]::InvariantCulture) + '%'
    $markdown.Add('| Version | Median speed (range) | Change |')
    $markdown.Add('|---|---:|---:|')
    $markdown.Add("| $BaselineVersion | $basePlayerText | - |")
    $markdown.Add("| $CandidateVersion | $candidatePlayerText | $playerChangeText |")
    $markdown.Add('')
    $markdown.Add('Raw data: `results.json`, `decoder-runs.csv`, `player-runs.csv`, and the per-run logs.')
    $markdown | Set-Content -LiteralPath (Join-Path $resultRootFull 'comparison.md') -Encoding UTF8

    $testComplete = $true
    $global:LASTEXITCODE = 0
    Write-Output 'T58 PASS: decoder and player A/B benchmarks completed with full DLL runtimes.'
    Write-Output "T58 report: $(Join-Path $resultRootFull 'comparison.md')"
    $decoderSummary | Format-Table Output,ThreadMode,BaselineMedianFps,CandidateMedianFps,ChangePercent -AutoSize | Out-String | Write-Output
    $playerSummary | Format-Table BaselineMedianSpeed,CandidateMedianSpeed,ChangePercent -AutoSize | Out-String | Write-Output
} finally {
    $env:PATH = $savedPath
    if ($testComplete -and $stageExtracted) {
        $stageFull = [IO.Path]::GetFullPath($stageRoot)
        if ($stageFull.StartsWith(($tempRoot.TrimEnd('\') + '\'),[StringComparison]::OrdinalIgnoreCase) -and
            $stageFull -ne $tempRoot.TrimEnd('\')) {
            Remove-Item -LiteralPath $stageFull -Recurse -Force
        } else {
            Write-Warning "T58 retained stage because cleanup path failed its guard: $stageFull"
        }
    } elseif (Test-Path -LiteralPath $stageRoot) {
        Write-Warning "T58 did not complete; retained baseline stage for inspection: $stageRoot"
    }
}
