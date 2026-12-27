param(
    [string]$InputPath = '',
    [ValidateRange(30, 100000)] [int]$Frames = 300,
    [ValidateRange(1, 10)] [int]$Runs = 3,
    [string]$ReportDirectory = ''
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
if (Test-Path -LiteralPath (Join-Path $projectRoot 'agent\env.ps1')) {
    . (Join-Path $projectRoot 'agent\env.ps1')
}

$ffmpeg = Join-Path $projectRoot 'install\bin\ffmpeg.exe'
if (-not (Test-Path -LiteralPath $ffmpeg -PathType Leaf)) {
    throw "FFmpeg runtime is missing: $ffmpeg"
}

if (-not $InputPath) {
    $InputPath = Join-Path $projectRoot 'samples\av1\test_av1.ivf'
}
$InputPath = [IO.Path]::GetFullPath($InputPath)
if (-not (Test-Path -LiteralPath $InputPath -PathType Leaf)) {
    Write-Output "T90 SKIP: AV1 fixture is missing; pass -InputPath <AV1/IVF/WebM file> to run the benchmark."
    exit 0
}

$decoderText = (& $ffmpeg -hide_banner -decoders 2>$null) -join "`n"
foreach ($decoder in @('av1', 'libdav1d')) {
    if ($decoderText -notmatch ("(?m)^\s*V\S+\s+" + [regex]::Escape($decoder) + '\s')) {
        throw "Required decoder is missing from FFmpeg: $decoder"
    }
}

if (-not $ReportDirectory) {
    $ReportDirectory = Join-Path $projectRoot 'tests\results\dav1d_av1_benchmark\latest'
}
New-Item -ItemType Directory -Path $ReportDirectory -Force | Out-Null
$logDirectory = Join-Path $ReportDirectory 'logs'
New-Item -ItemType Directory -Path $logDirectory -Force | Out-Null

$threadModes = @(1, 2, 4, 8, 0)
$rows = [Collections.Generic.List[object]]::new()

function Get-Median([double[]]$Values) {
    $sorted = @($Values | Sort-Object)
    if ($sorted.Count -eq 0) { return $null }
    if ($sorted.Count % 2 -eq 1) { return [double]$sorted[[int]($sorted.Count / 2)] }
    return ([double]$sorted[$sorted.Count / 2 - 1] + [double]$sorted[$sorted.Count / 2]) / 2.0
}

function Invoke-DecodeBenchmark {
    param(
        [string]$Decoder,
        [int]$Threads,
        [int]$Run
    )

    $threadLabel = if ($Threads -eq 0) { 'auto' } else { [string]$Threads }
    $logPath = Join-Path $logDirectory ("{0}-threads-{1}-run-{2}.log" -f $Decoder, $threadLabel, $Run)
    $arguments = @('-hide_banner', '-nostdin', '-loglevel', 'info', '-benchmark')
    if ($Decoder -eq 'av1') {
        # In this FFmpeg build the native AV1 decoder exposes the GPU-backed
        # path.  Let FFmpeg select the installed DXVA/D3D11/CUDA backend so
        # the comparison measures the actual built-in decoder path.
        $arguments += @('-hwaccel', 'auto')
    } else {
        # Keep the Dav1d side of the comparison strictly software-only even
        # if a future FFmpeg default starts probing hardware automatically.
        $arguments += @('-hwaccel', 'none')
    }
    $arguments += @(
        '-threads', [string]$Threads, '-c:v', $Decoder, '-i', $InputPath,
        '-frames:v', [string]$Frames, '-an', '-f', 'null', 'NUL'
    )
    $savedErrorActionPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = @(& $ffmpeg @arguments 2>&1)
        $exitCode = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $savedErrorActionPreference
    }
    $output | Set-Content -LiteralPath $logPath -Encoding UTF8
    if ($exitCode -ne 0) {
        throw "$Decoder/$threadLabel run $Run failed with exit code $exitCode. See $logPath"
    }

    $text = $output -join "`n"
    if ($text -notmatch 'rtime=([0-9]+(?:\.[0-9]+)?)s') {
        throw "$Decoder/$threadLabel run $Run did not report FFmpeg benchmark rtime. See $logPath"
    }
    $rtime = [double]::Parse($Matches[1], [Globalization.CultureInfo]::InvariantCulture)
    if ($rtime -le 0) { throw "$Decoder/$threadLabel run $Run reported an invalid rtime=$rtime." }
    $fps = $Frames / $rtime
    return [pscustomobject]@{
        Decoder = $Decoder
        Threads = $threadLabel
        Run = $Run
        Frames = $Frames
        RTimeSeconds = [math]::Round($rtime, 6)
        FPS = [math]::Round($fps, 3)
        Log = $logPath
    }
}

foreach ($decoder in @('av1', 'libdav1d')) {
    foreach ($threads in $threadModes) {
        for ($run = 1; $run -le $Runs; $run++) {
            $row = Invoke-DecodeBenchmark -Decoder $decoder -Threads $threads -Run $run
            $rows.Add($row)
            Write-Output ("T90 {0} threads={1} run={2}: {3} FPS" -f $decoder, $row.Threads, $run, $row.FPS)
        }
    }
}

$summaries = foreach ($decoder in @('av1', 'libdav1d')) {
    $decoderRows = @($rows | Where-Object Decoder -eq $decoder)
    $modes = foreach ($group in ($decoderRows | Group-Object Threads)) {
        $values = @($group.Group | ForEach-Object { [double]$_.FPS })
        [pscustomobject]@{
            Decoder = $decoder
            Threads = $group.Name
            MedianFPS = [math]::Round((Get-Median $values), 3)
            MaxFPS = [math]::Round((($values | Measure-Object -Maximum).Maximum), 3)
            MinFPS = [math]::Round((($values | Measure-Object -Minimum).Minimum), 3)
            Runs = $values.Count
        }
    }
    $best = $modes | Sort-Object MedianFPS -Descending | Select-Object -First 1
    [pscustomobject]@{
        Decoder = $decoder
        BestThreads = $best.Threads
        BestMedianFPS = $best.MedianFPS
        BestMaxFPS = $best.MaxFPS
        BestMinFPS = $best.MinFPS
        Modes = @($modes)
    }
}

$av1 = $summaries | Where-Object Decoder -eq 'av1'
$dav1d = $summaries | Where-Object Decoder -eq 'libdav1d'
$winner = if ($dav1d.BestMedianFPS -ge $av1.BestMedianFPS) { 'libdav1d' } else { 'av1' }
$winnerByMaxFPS = if ($dav1d.BestMaxFPS -ge $av1.BestMaxFPS) { 'libdav1d' } else { 'av1' }
$result = [pscustomobject]@{
    Test = 'T90'
    InputPath = $InputPath
    Frames = $Frames
    Runs = $Runs
    ThreadModes = $threadModes
    Decoders = $summaries
    WinnerByBestMedianFPS = $winner
    WinnerByBestMaxFPS = $winnerByMaxFPS
    NativeAV1HardwareAcceleration = 'auto'
    Dav1dVersion = '1.6.0'
    GeneratedUtc = [DateTime]::UtcNow.ToString('o')
}
$result | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $ReportDirectory 'latest.json') -Encoding UTF8

$markdown = [Collections.Generic.List[string]]::new()
$markdown.Add('# AV1 decoder benchmark')
$markdown.Add('')
$markdown.Add("Input: ``$InputPath``; frames: $Frames; runs per thread mode: $Runs.")
$markdown.Add('The native `av1` decoder is run with `-hwaccel auto`; `libdav1d` is the software path. FPS is `frames / FFmpeg -benchmark rtime`; the best mode is selected by median FPS.')
$markdown.Add('')
$markdown.Add('| Decoder | Best threads | Median FPS | Max FPS | Min FPS |')
$markdown.Add('|---|---:|---:|---:|---:|')
foreach ($summary in $summaries) {
    $markdown.Add("| $($summary.Decoder) | $($summary.BestThreads) | $($summary.BestMedianFPS) | $($summary.BestMaxFPS) | $($summary.BestMinFPS) |")
}
$markdown.Add('')
$markdown.Add("Winner by best median FPS: **$winner**.")
$markdown.Add("Winner by best single-run FPS: **$winnerByMaxFPS**.")
$markdown.Add('')
$markdown.Add('| Decoder | Threads | Median FPS | Max FPS | Min FPS |')
$markdown.Add('|---|---:|---:|---:|---:|')
foreach ($summary in $summaries) {
    foreach ($mode in $summary.Modes) {
        $markdown.Add("| $($mode.Decoder) | $($mode.Threads) | $($mode.MedianFPS) | $($mode.MaxFPS) | $($mode.MinFPS) |")
    }
}
$markdown -join "`n" | Set-Content -LiteralPath (Join-Path $ReportDirectory 'latest.md') -Encoding UTF8
Write-Output "T90 PASS: compared native av1 (-hwaccel auto) and dav1d 1.6.0; median winner=$winner, max-FPS winner=$winnerByMaxFPS. Reports: $ReportDirectory"
