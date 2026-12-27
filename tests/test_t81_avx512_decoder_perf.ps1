param(
    [ValidateRange(12, 600)] [int]$Frames = 120,
    [ValidateRange(1, 10)] [int]$Runs = 5,
    [string]$ResultRoot = 'R:\tests\results\jpeg2000_simd'
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
. (Join-Path $root 'agent\env.ps1')
[Threading.Thread]::CurrentThread.CurrentCulture = [Globalization.CultureInfo]::InvariantCulture
[Threading.Thread]::CurrentThread.CurrentUICulture = [Globalization.CultureInfo]::InvariantCulture

$ffmpeg = Join-Path $root 'install\bin\ffmpeg.exe'
$python = Join-Path $root 'msys64\ucrt64\bin\python.exe'
$compress = Join-Path $root 'msys64\ucrt64\bin\opj_compress.exe'
$fixture = Join-Path $ResultRoot 'fixture_9bit.j2k'
$raw = Join-Path $ResultRoot 'fixture_9bit.rawl'
$records = [Collections.Generic.List[object]]::new()
$oldPath = $env:PATH

function Ensure-Fixture {
    if (Test-Path -LiteralPath $fixture -PathType Leaf) { return }
    New-Item -ItemType Directory -Path $ResultRoot -Force | Out-Null
    $generator = Join-Path $root 'tmp\make_t81_fixture.py'
    $rawEscaped = $raw.Replace('\', '\\')
    @"
from pathlib import Path
w, h, comps, depth = 1920, 1080, 3, 9
out = Path('$rawEscaped')
state = 0x12345678
with out.open('wb') as stream:
    for component in range(comps):
        plane = bytearray(w * h * 2)
        for index in range(w * h):
            state = (state * 1664525 + 1013904223) & 0xffffffff
            value = ((state >> 23) + index * 17 + component * 31) & ((1 << depth) - 1)
            plane[index * 2] = value & 0xff
            plane[index * 2 + 1] = value >> 8
        stream.write(plane)
"@ | Set-Content -LiteralPath $generator -Encoding UTF8
    try {
        & $python $generator
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $raw -PathType Leaf)) {
            throw 'T81 could not generate the 9-bit planar fixture.'
        }
        & $compress -i $raw -o $fixture -F '1920,1080,3,9,u' -n 5 -mct 0 | Out-Null
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $fixture -PathType Leaf)) {
            throw 'T81 could not encode the 9-bit JPEG 2000 fixture.'
        }
    } finally {
        Remove-Item -LiteralPath $generator -Force -ErrorAction SilentlyContinue
    }
}

function Get-Median {
    param([double[]]$Values)
    $ordered = @($Values | Sort-Object)
    if (-not $ordered.Count) { return [double]::NaN }
    if (($ordered.Count % 2) -eq 1) { return [double]$ordered[[int][math]::Floor($ordered.Count / 2)] }
    $mid = [int]($ordered.Count / 2)
    return ([double]$ordered[$mid - 1] + [double]$ordered[$mid]) / 2.0
}

function Invoke-Decode {
    param([string]$Mode, [int]$Run, [switch]$Warmup)
    $tag = "t81-$Mode-$Run"
    $stdoutPath = Join-Path $ResultRoot "$tag.out"
    $stderrPath = Join-Path $ResultRoot "$tag.err"
    $args = @(
        '-hide_banner', '-nostdin', '-loglevel', 'info', '-nostats', '-benchmark',
        '-threads:v', '1', '-c:v', 'jpeg2000_nvjpeg'
    )
    if ($Mode -eq 'avx2') { $args += @('-cpuflags', '-avx512') }
    elseif ($Mode -eq 'avx512') { $args += @('-cpuflags', 'avx512') }
    $args += @('-stream_loop', '-1', '-f', 'image2', '-i', $fixture,
               '-frames:v', "$Frames", '-an', '-progress', 'pipe:1', '-f', 'null', 'NUL')
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $process = Start-HiddenTestProcess -FilePath $ffmpeg `
        -WorkingDirectory (Split-Path -Parent $ffmpeg) -Arguments $args `
        -Stdout $stdoutPath -Stderr $stderrPath
    $exitCode = Wait-TestExit $process 240
    $timer.Stop()
    $stdout = Get-Content -Raw -LiteralPath $stdoutPath
    $stderr = Get-Content -Raw -LiteralPath $stderrPath
    if ($exitCode -ne 0) { throw "T81 $tag failed with exit code $exitCode; see $stderrPath" }
    if ($stdout -notmatch "(?m)^frame=$Frames\s*$" -or $stdout -notmatch '(?m)^progress=end\s*$') {
        throw "T81 $tag decoded an unexpected frame count."
    }
    $bench = [regex]::Match($stderr, 'bench:\s+utime=([0-9.]+)s\s+stime=([0-9.]+)s\s+rtime=([0-9.]+)s')
    if (-not $bench.Success) { throw "T81 $tag has no benchmark timing." }
    $counter = [regex]::Match($stderr, 'transfer counters: DtoH calls=(\d+) bytes=(\d+), CPU pack calls=(\d+) bytes=(\d+)')
    if (-not $counter.Success -or [int64]$counter.Groups[3].Value -lt 1) {
        throw "T81 $tag did not use the system-memory CPU pack path."
    }
    $record = [pscustomobject]@{
        Mode = $Mode; Run = $Run; Warmup = [bool]$Warmup; Frames = $Frames
        UserSeconds = [double]$bench.Groups[1].Value
        SystemSeconds = [double]$bench.Groups[2].Value
        WallSeconds = [double]$bench.Groups[3].Value
        FPS = $Frames / [double]$bench.Groups[3].Value
        CpuSecondsPerFrame = ([double]$bench.Groups[1].Value + [double]$bench.Groups[2].Value) / $Frames
        CpuPackCalls = [int64]$counter.Groups[3].Value
        CpuPackBytes = [int64]$counter.Groups[4].Value
        Stderr = $stderrPath
    }
    if (-not $Warmup) { $records.Add($record) }
    return $record
}

try {
    New-Item -ItemType Directory -Path $ResultRoot -Force | Out-Null
    Ensure-Fixture
    foreach ($mode in @('avx2', 'avx512')) {
        [void](Invoke-Decode -Mode $mode -Run 0 -Warmup)
        for ($run = 1; $run -le $Runs; $run++) {
            [void](Invoke-Decode -Mode $mode -Run $run)
        }
    }
    $summary = foreach ($mode in @('avx2', 'avx512')) {
        $rows = @($records | Where-Object Mode -eq $mode)
        [pscustomobject]@{
            Mode = $mode
            MedianFPS = Get-Median @($rows | ForEach-Object { [double]$_.FPS })
            MedianCpuSecondsPerFrame = Get-Median @($rows | ForEach-Object { [double]$_.CpuSecondsPerFrame })
            MedianWallSeconds = Get-Median @($rows | ForEach-Object { [double]$_.WallSeconds })
            MinFPS = ($rows.FPS | Measure-Object -Minimum).Minimum
            MaxFPS = ($rows.FPS | Measure-Object -Maximum).Maximum
        }
    }
    $avx2 = @($summary | Where-Object Mode -eq 'avx2')[0]
    $avx512 = @($summary | Where-Object Mode -eq 'avx512')[0]
    $report = [ordered]@{
        Test = 'T81 AVX512 full decoder performance'
        Input = $fixture
        Frames = $Frames
        Runs = $Runs
        Measurements = $records
        Summary = $summary
        FPSChangePercent = 100.0 * ($avx512.MedianFPS / $avx2.MedianFPS - 1.0)
        CpuChangePercent = 100.0 * ($avx512.MedianCpuSecondsPerFrame / $avx2.MedianCpuSecondsPerFrame - 1.0)
    }
    $report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $ResultRoot 't81_avx512_decoder.json') -Encoding UTF8
    $md = @(
        '# T81 AVX2 versus AVX512 full decoder performance',
        '',
        "- Fixture: ``$fixture`` (1920x1080, 9-bit planar JPEG 2000; CPU pack path active)",
        "- Frames per run: $Frames",
        "- Measured runs per mode: $Runs (one warm-up excluded)",
        '',
        '| Runtime flags | Median FPS | FPS range | CPU s/frame | Median wall s |',
        '|---|---:|---:|---:|---:|'
    )
    foreach ($row in $summary) {
        $md += ('| {0} | {1:N3} | {2:N3}-{3:N3} | {4:N6} | {5:N3} |' -f `
            $row.Mode, $row.MedianFPS, $row.MinFPS, $row.MaxFPS,
            $row.MedianCpuSecondsPerFrame, $row.MedianWallSeconds)
    }
    $md += ''
    $md += ('AVX512 versus AVX2: FPS {0:N2}%; CPU time {1:N2}%.' -f `
        $report.FPSChangePercent, $report.CpuChangePercent)
    $md | Set-Content -LiteralPath (Join-Path $ResultRoot 't81_avx512_decoder.md') -Encoding UTF8
    Write-Output "T81 PASS: AVX2 and AVX512 decoder paths matched the CPU pack contract; report: $(Join-Path $ResultRoot 't81_avx512_decoder.md')"
    $global:LASTEXITCODE = 0
}
finally {
    $env:PATH = $oldPath
}
