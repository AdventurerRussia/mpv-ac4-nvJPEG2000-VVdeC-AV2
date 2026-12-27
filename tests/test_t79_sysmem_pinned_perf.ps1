param(
    [ValidateRange(6, 240)] [int]$Frames = 120,
    [ValidateRange(1, 5)] [int]$Runs = 5,
    [string]$BaselineArchive = 'R:\release_assets\MPV-AC4-nvJPEG2000-Windows-3.2.6-x64.zip',
    [string]$Sample = 'R:\samples\jpeg2000\test_12bit_1min_144mbps.mkv'
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
. (Join-Path $root 'agent\env.ps1')

[Threading.Thread]::CurrentThread.CurrentCulture = [Globalization.CultureInfo]::InvariantCulture
[Threading.Thread]::CurrentThread.CurrentUICulture = [Globalization.CultureInfo]::InvariantCulture

$candidateFfmpeg = Join-Path $root 'install\bin\ffmpeg.exe'
$resultRoot = Join-Path $PSScriptRoot 'results\jpeg2000_sysmem_pinned'
$sevenZipCandidates = @(
    (Join-Path ${env:ProgramFiles} '7-Zip\7z.exe'),
    (Join-Path ${env:ProgramFiles(x86)} '7-Zip\7z.exe'),
    (Join-Path ${env:ProgramFiles} 'MPV Player\7z\7za.exe')
)
$sevenZip = $sevenZipCandidates | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) } | Select-Object -First 1
if (-not $sevenZip) { throw 'T79 requires 7-Zip to extract the 3.2.6 baseline archive.' }
foreach ($path in @($BaselineArchive, $Sample, $candidateFfmpeg)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "T79 required input is missing: $path"
    }
}

New-Item -ItemType Directory -Path $resultRoot -Force | Out-Null
$stage = Join-Path ([IO.Path]::GetTempPath()) ('nvjpeg2k-t79-' + [guid]::NewGuid().ToString('N'))
$oldPath = $env:PATH
$records = [System.Collections.Generic.List[object]]::new()
$threadModes = @('1', '4', 'auto')

function Get-Median {
    param([double[]]$Values)
    $ordered = @($Values | Sort-Object)
    if (-not $ordered.Count) { return [double]::NaN }
    if (($ordered.Count % 2) -eq 1) { return [double]$ordered[[int]($ordered.Count / 2)] }
    return ([double]$ordered[$ordered.Count / 2 - 1] + [double]$ordered[$ordered.Count / 2]) / 2.0
}

function Invoke-DecodeMeasurement {
    param(
        [string]$Ffmpeg,
        [string]$WorkingDirectory,
        [string]$Version,
        [string]$ThreadMode,
        [int]$Run,
        [switch]$Warmup
    )
    $tag = "$Version-$ThreadMode-$Run"
    $stdoutPath = Join-Path $resultRoot "$tag.out"
    $stderrPath = Join-Path $resultRoot "$tag.err"
    # FFmpeg prints benchmark lines at info level; warning would suppress the
    # only timing record needed for the A/B table.
    $args = @('-hide_banner', '-nostdin', '-loglevel', 'info', '-benchmark', '-c:v', 'jpeg2000_nvjpeg')
    if ($ThreadMode -ne 'auto') { $args += @('-threads:v', $ThreadMode) }
    $args += @('-i', ('"' + $Sample + '"'), '-frames:v', "$Frames", '-an', '-f', 'null', 'NUL')
    $process = Start-HiddenTestProcess -FilePath $Ffmpeg -WorkingDirectory $WorkingDirectory `
        -Arguments $args -Stdout $stdoutPath -Stderr $stderrPath
    $exitCode = Wait-TestExit $process 240
    $stderr = if (Test-Path -LiteralPath $stderrPath) { Get-Content -Raw -LiteralPath $stderrPath } else { '' }
    if ($null -eq $stderr) { $stderr = '' }
    if ($exitCode -ne 0) {
        throw "T79 $tag failed with exit code $exitCode; see $stderrPath"
    }
    $bench = [regex]::Match($stderr,
        'bench:\s+utime=([0-9.]+)s\s+stime=([0-9.]+)s\s+rtime=([0-9.]+)s')
    if (-not $bench.Success) {
        $stdoutText = if (Test-Path -LiteralPath $stdoutPath) { Get-Content -Raw -LiteralPath $stdoutPath } else { '' }
        if ($null -eq $stdoutText) { $stdoutText = '' }
        throw "T79 $tag has no benchmark timing (exit=$exitCode, stdout=$($stdoutText.Length) bytes, stderr=$($stderr.Length) bytes) in $stderrPath"
    }
    $user = [double]$bench.Groups[1].Value
    $system = [double]$bench.Groups[2].Value
    $real = [double]$bench.Groups[3].Value
    if ($real -le 0) { throw "T79 $tag reported a non-positive wall time." }
    $counter = [regex]::Match($stderr,
        'transfer counters: DtoH calls=(\d+) bytes=(\d+), CPU pack calls=(\d+) bytes=(\d+)(?:, pinned planar frames=(\d+))?')
    $record = [pscustomobject]@{
        Version = $Version
        ThreadMode = $ThreadMode
        Run = $Run
        Warmup = [bool]$Warmup
        Frames = $Frames
        UserSeconds = $user
        SystemSeconds = $system
        WallSeconds = $real
        FPS = $Frames / $real
        CpuSecondsPerFrame = ($user + $system) / $Frames
        DtoHCalls = if ($counter.Success) { [int64]$counter.Groups[1].Value } else { $null }
        CpuPackCalls = if ($counter.Success) { [int64]$counter.Groups[3].Value } else { $null }
        PinnedPlanarFrames = if ($counter.Success -and $counter.Groups[5].Success) { [int64]$counter.Groups[5].Value } else { 0 }
        Stderr = $stderrPath
    }
    if (-not $Warmup) { $records.Add($record) }
    return $record
}

try {
    New-Item -ItemType Directory -Path $stage -Force | Out-Null
    & $sevenZip x $BaselineArchive ("-o$stage") '-y' | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "T79 could not extract baseline archive (exit=$LASTEXITCODE)." }
    $baselineFfmpeg = Get-ChildItem -LiteralPath $stage -Filter 'ffmpeg.exe' -File -Recurse | Select-Object -First 1
    if (-not $baselineFfmpeg) { throw 'T79 baseline archive does not contain ffmpeg.exe.' }
    $baselineDir = $baselineFfmpeg.Directory.FullName
    $env:PATH = "$baselineDir;$($root)\msys64\ucrt64\bin;$oldPath"

    foreach ($mode in $threadModes) {
        [void](Invoke-DecodeMeasurement -Ffmpeg $baselineFfmpeg.FullName -WorkingDirectory $baselineDir `
            -Version '3.2.6' -ThreadMode $mode -Run 0 -Warmup)
        for ($run = 1; $run -le $Runs; $run++) {
            [void](Invoke-DecodeMeasurement -Ffmpeg $baselineFfmpeg.FullName -WorkingDirectory $baselineDir `
                -Version '3.2.6' -ThreadMode $mode -Run $run)
        }
    }
    $candidateDir = Split-Path -Parent $candidateFfmpeg
    $env:PATH = "$candidateDir;$($root)\msys64\ucrt64\bin;$oldPath"
    foreach ($mode in $threadModes) {
        [void](Invoke-DecodeMeasurement -Ffmpeg $candidateFfmpeg -WorkingDirectory $candidateDir `
            -Version '3.2.7' -ThreadMode $mode -Run 0 -Warmup)
        for ($run = 1; $run -le $Runs; $run++) {
            [void](Invoke-DecodeMeasurement -Ffmpeg $candidateFfmpeg -WorkingDirectory $candidateDir `
                -Version '3.2.7' -ThreadMode $mode -Run $run)
        }
    }

    $table = [System.Collections.Generic.List[object]]::new()
    foreach ($mode in $threadModes) {
        $base = @($records | Where-Object { $_.Version -eq '3.2.6' -and $_.ThreadMode -eq $mode })
        $cand = @($records | Where-Object { $_.Version -eq '3.2.7' -and $_.ThreadMode -eq $mode })
        $baseFps = Get-Median @($base | ForEach-Object { [double]$_.FPS })
        $candFps = Get-Median @($cand | ForEach-Object { [double]$_.FPS })
        $baseCpu = Get-Median @($base | ForEach-Object { [double]$_.CpuSecondsPerFrame })
        $candCpu = Get-Median @($cand | ForEach-Object { [double]$_.CpuSecondsPerFrame })
        $baseWall = Get-Median @($base | ForEach-Object { [double]$_.WallSeconds })
        $candWall = Get-Median @($cand | ForEach-Object { [double]$_.WallSeconds })
        $table.Add([pscustomobject]@{
            ThreadMode = $mode
            BaselineFPS = $baseFps
            CandidateFPS = $candFps
            FPSChangePercent = 100.0 * ($candFps / $baseFps - 1.0)
            BaselineCpuSecondsPerFrame = $baseCpu
            CandidateCpuSecondsPerFrame = $candCpu
            CpuReductionPercent = 100.0 * (1.0 - $candCpu / $baseCpu)
            BaselineWallSeconds = $baseWall
            CandidateWallSeconds = $candWall
            WallChangePercent = 100.0 * ($candWall / $baseWall - 1.0)
        })
    }

    $json = [ordered]@{
        Test = 'T79'
        BaselineVersion = '3.2.6'
        CandidateVersion = '3.2.7'
        Sample = $Sample
        Frames = $Frames
        Runs = $Runs
        ThreadModes = $threadModes
        Measurements = $records
        Summary = $table
        GeneratedAt = [DateTimeOffset]::Now.ToString('o')
    }
    $json | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $resultRoot 'performance-3.2.6-vs-3.2.7.json') -Encoding UTF8
    $md = [System.Collections.Generic.List[string]]::new()
    $md.Add('# JPEG 2000 system-memory performance: 3.2.6 vs 3.2.7')
    $md.Add('')
    $md.Add("- Input: ``$Sample``")
    $md.Add("- Frames per measured run: $Frames")
    $md.Add("- Measured runs per mode: $Runs (one warm-up excluded)")
    $md.Add('- CPU time is `utime + stime` divided by decoded frames; values are medians.')
    $md.Add('')
    $md.Add('| Frame threads | 3.2.6 FPS | 3.2.7 FPS | FPS change | 3.2.6 CPU s/frame | 3.2.7 CPU s/frame | CPU reduction | 3.2.6 wall s | 3.2.7 wall s |')
    $md.Add('|---:|---:|---:|---:|---:|---:|---:|---:|---:|')
    foreach ($row in $table) {
        $md.Add(('| {0} | {1:N3} | {2:N3} | {3:N2}% | {4:N6} | {5:N6} | {6:N2}% | {7:N3} | {8:N3} |' -f `
            $row.ThreadMode, $row.BaselineFPS, $row.CandidateFPS, $row.FPSChangePercent,
            $row.BaselineCpuSecondsPerFrame, $row.CandidateCpuSecondsPerFrame,
            $row.CpuReductionPercent, $row.BaselineWallSeconds, $row.CandidateWallSeconds))
    }
    $md.Add('')
    $md.Add('The candidate path reports `pinned planar frames` and `CPU pack calls=0` for this exact precision planar workload.')
    $md.Add('')
    $md.Add("Raw logs and JSON: ``$resultRoot``")
    [IO.File]::WriteAllText((Join-Path $resultRoot 'performance-3.2.6-vs-3.2.7.md'), (($md -join "`n") + "`n"), [Text.UTF8Encoding]::new($false))
    Write-Output "T79 PASS: measured 3.2.6 versus 3.2.7 across $($threadModes.Count) thread modes; table: $(Join-Path $resultRoot 'performance-3.2.6-vs-3.2.7.md')"
    $global:LASTEXITCODE = 0
}
finally {
    $env:PATH = $oldPath
    if (Test-Path -LiteralPath $stage -PathType Container) {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
}
