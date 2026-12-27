$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
. (Join-Path $root 'agent\env.ps1')

[Threading.Thread]::CurrentThread.CurrentCulture = [Globalization.CultureInfo]::InvariantCulture
[Threading.Thread]::CurrentThread.CurrentUICulture = [Globalization.CultureInfo]::InvariantCulture

$ffmpeg = Join-Path $root 'install\bin\ffmpeg.exe'
$sample = Join-Path $root 'samples\jpeg2000\test_12bit_1min_144mbps.mkv'
$compare = Join-Path $root 'agent\j2k_compare.ps1'
$resultRoot = Join-Path $PSScriptRoot 'results\jpeg2000_sysmem_pinned'
$frames = 6

foreach ($path in @($ffmpeg, $sample, $compare)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "T78 required input is missing: $path"
    }
}

if (-not (Test-Path -LiteralPath (Join-Path $env:SystemRoot 'System32\nvcuda.dll') -PathType Leaf)) {
    Write-Output 'T78 SKIP: NVIDIA CUDA driver is unavailable.'
    $global:LASTEXITCODE = 0
    return
}

New-Item -ItemType Directory -Path $resultRoot -Force | Out-Null
$oldPath = $env:PATH
$env:PATH = (Join-Path $root 'install\bin') + ';' + (Join-Path $root 'msys64\ucrt64\bin') + ';' + $oldPath
try {
    $compareReport = Join-Path $resultRoot 'compare'
    if (Test-Path -LiteralPath $compareReport -PathType Container) {
        Remove-Item -LiteralPath $compareReport -Recurse -Force
    }
    $global:LASTEXITCODE = 0
    $compareOutput = @(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $compare `
        -InputPath $sample -Frames $frames -Paths Sysmem -Report $compareReport)
    $compareExit = $LASTEXITCODE
    $compareJson = Join-Path $compareReport 'report.json'
    if ($compareExit -ne 0 -or -not (Test-Path -LiteralPath $compareJson -PathType Leaf)) {
        throw "T78 differential comparison failed (exit=$compareExit): $($compareOutput -join ' ')"
    }
    $comparison = Get-Content -Raw -LiteralPath $compareJson | ConvertFrom-Json
    $comparisonResult = @($comparison.results | Where-Object { $_.path -eq 'Sysmem' })[0]
    if (-not $comparisonResult -or $comparisonResult.status -ne 'PASS') {
        throw "T78 native-versus-nvJPEG2000 comparison did not pass. See $compareJson"
    }

    $stdoutPath = Join-Path $resultRoot 'runtime.out'
    $stderrPath = Join-Path $resultRoot 'runtime.err'
    $arguments = @(
        '-hide_banner', '-loglevel', 'debug', '-nostats', '-benchmark',
        '-threads:v', '1', '-c:v', 'jpeg2000_nvjpeg', '-i', ('"' + $sample + '"'),
        '-frames:v', "$frames", '-an', '-f', 'null', 'NUL'
    )
    $process = Start-HiddenTestProcess -FilePath $ffmpeg -WorkingDirectory (Split-Path -Parent $ffmpeg) `
        -Arguments $arguments -Stdout $stdoutPath -Stderr $stderrPath
    $exitCode = Wait-TestExit $process 180
    $stderr = Get-Content -Raw -LiteralPath $stderrPath
    $stdout = Get-Content -Raw -LiteralPath $stdoutPath
    if ($exitCode -ne 0) {
        if ($stderr -match 'cuInit failed \((100|35)\)|CUDA device \d+ is not available \((100|35)\)') {
            Write-Output 'T78 SKIP: NVIDIA CUDA device is present but unavailable to the process.'
            $global:LASTEXITCODE = 0
            return
        }
        throw "T78 runtime decode failed with exit code $exitCode; see $stderrPath"
    }
    if ($stdout -notmatch "(?m)^frame=\s*$frames\s*$" -or
        $stdout -notmatch '(?m)^progress=end\s*$') {
        throw "T78 did not decode exactly $frames frames. See $stdoutPath"
    }
    $counter = [regex]::Match($stderr,
        'transfer counters: DtoH calls=(\d+) bytes=(\d+), CPU pack calls=(\d+) bytes=(\d+), pinned planar frames=(\d+)')
    if (-not $counter.Success) {
        throw 'T78 did not report the extended transfer counters.'
    }
    if ([int64]$counter.Groups[3].Value -ne 0 -or [int64]$counter.Groups[5].Value -lt 1) {
        throw "T78 pinned path contract failed: CPU pack calls=$($counter.Groups[3].Value), pinned frames=$($counter.Groups[5].Value)."
    }

    $report = [ordered]@{
        Test = 'T78'
        Version = '3.2.7'
        CapturedAt = [DateTimeOffset]::Now.ToString('o')
        Input = $sample
        Frames = $frames
        Threads = 1
        DifferentialStatus = $comparisonResult.status
        DifferentialReport = $compareJson
        DtoHCalls = [int64]$counter.Groups[1].Value
        DtoHBytes = [int64]$counter.Groups[2].Value
        CpuPackCalls = [int64]$counter.Groups[3].Value
        CpuPackBytes = [int64]$counter.Groups[4].Value
        PinnedPlanarFrames = [int64]$counter.Groups[5].Value
        RuntimeStdout = $stdoutPath
        RuntimeStderr = $stderrPath
    }
    $report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $resultRoot 'latest.json') -Encoding UTF8
    Write-Output "T78 PASS: $frames system-memory frames matched native output; pinned planar output active and CPU pack calls=0."
    Write-Output "T78 report: $(Join-Path $resultRoot 'latest.json')"
    $global:LASTEXITCODE = 0
}
finally {
    $env:PATH = $oldPath
}
