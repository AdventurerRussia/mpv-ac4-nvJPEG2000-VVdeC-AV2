$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
. (Join-Path $root 'agent\env.ps1')

[Threading.Thread]::CurrentThread.CurrentCulture = [Globalization.CultureInfo]::InvariantCulture
[Threading.Thread]::CurrentThread.CurrentUICulture = [Globalization.CultureInfo]::InvariantCulture

$ffmpeg = Join-Path $root 'install\bin\ffmpeg.exe'
$sample = Join-Path $root 'samples\jpeg2000\test_4k_30s.mkv'
$outputRoot = Join-Path $PSScriptRoot 'results\nvjpeg2k_frame_concurrency'
$frames = 12
$oldPath = $env:PATH

foreach ($path in @($ffmpeg, $sample)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "T57 required input is missing: $path"
    }
}
if (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll" -PathType Leaf)) {
    Write-Output 'T57 SKIP: NVIDIA CUDA driver is unavailable.'
    $global:LASTEXITCODE = 0
    return
}

New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
$env:PATH = (Join-Path $root 'install\bin') + ';' + $oldPath

function Invoke-T57Ffmpeg {
    param(
        [Parameter(Mandatory)][string]$Name,
        [Parameter(Mandatory)][int]$ThreadCount,
        [Parameter(Mandatory)][bool]$CudaOutput,
        [int]$FrameCount = $frames
    )

    $stdout = Join-Path $outputRoot "$Name.out"
    $stderr = Join-Path $outputRoot "$Name.err"
    $arguments = @('-hide_banner', '-loglevel', 'debug', '-nostats')
    if ($CudaOutput) {
        $arguments += @('-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda')
    }
    $arguments += @(
        '-threads:v', "$ThreadCount", '-c:v', 'jpeg2000_nvjpeg',
        '-i', ('"' + $sample + '"'), '-frames:v', "$FrameCount",
        '-an', '-progress', 'pipe:1', '-f', 'null', 'NUL'
    )

    $process = Start-HiddenTestProcess -FilePath $ffmpeg -WorkingDirectory (Split-Path -Parent $ffmpeg) `
        -Arguments $arguments -Stdout $stdout -Stderr $stderr
    $exitCode = Wait-TestExit $process 180
    [pscustomobject]@{
        ExitCode = $exitCode
        Stdout = Get-Content -Raw -LiteralPath $stdout
        Stderr = Get-Content -Raw -LiteralPath $stderr
        StdoutPath = $stdout
        StderrPath = $stderr
    }
}

function Get-T57IntervalStats {
    param([Parameter(Mandatory)][string]$Log)

    $active = 0
    $maximum = 0
    $enters = 0
    $leaves = 0
    foreach ($line in ($Log -split "`r?`n")) {
        if ($line -match '\[jpeg2000_nvjpeg @ [^\]]+\] nvjpeg2k: frame decode enter') {
            $active++
            $enters++
            $maximum = [math]::Max($maximum, $active)
        } elseif ($line -match '\[jpeg2000_nvjpeg @ [^\]]+\] nvjpeg2k: frame decode leave') {
            $active--
            $leaves++
            if ($active -lt 0) {
                throw 'T57 saw a decode interval close before it opened.'
            }
        }
    }
    if ($active -ne 0 -or $enters -ne $leaves) {
        throw "T57 found unbalanced decode intervals: enters=$enters leaves=$leaves active=$active"
    }
    [pscustomobject]@{ Enters = $enters; Leaves = $leaves; MaxConcurrent = $maximum }
}

try {
    $probe = Invoke-T57Ffmpeg -Name 'hardware-probe' -ThreadCount 1 -CudaOutput $false -FrameCount 1
    if ($probe.ExitCode -ne 0) {
        if ($probe.Stderr -match 'cuInit failed \((100|35)\)|CUDA device \d+ is not available \((100|35)\)') {
            Write-Output 'T57 SKIP: NVIDIA CUDA driver is present but no usable CUDA device is available.'
            $global:LASTEXITCODE = 0
            return
        }
        throw "T57 hardware probe failed with exit code $($probe.ExitCode); see $($probe.StderrPath)"
    }

    $cases = @(
        [pscustomobject]@{ Name = 'system-t1'; Threads = 1; Cuda = $false; MinimumConcurrent = 1; MaximumConcurrent = 1 },
        [pscustomobject]@{ Name = 'system-t4'; Threads = 4; Cuda = $false; MinimumConcurrent = 2; MaximumConcurrent = $null },
        [pscustomobject]@{ Name = 'cuda-t4'; Threads = 4; Cuda = $true; MinimumConcurrent = 2; MaximumConcurrent = $null }
    )
    $results = [Collections.Generic.List[object]]::new()
    foreach ($case in $cases) {
        $run = Invoke-T57Ffmpeg -Name $case.Name -ThreadCount $case.Threads -CudaOutput $case.Cuda
        if ($run.ExitCode -ne 0) {
            throw "T57 $($case.Name) failed with exit code $($run.ExitCode); see $($run.StderrPath)"
        }
        if ($run.Stdout -notmatch "(?m)^frame=\s*$frames\s*$" -or
            $run.Stdout -notmatch '(?m)^progress=end\s*$') {
            throw "T57 $($case.Name) did not decode exactly $frames frames."
        }
        if ($case.Cuda) {
            $cudaIds = @([regex]::Matches($run.Stderr,
                '\[jpeg2000_nvjpeg @ ([^\]]+)\] nvjpeg2k: using CUDA frame planes') |
                ForEach-Object { $_.Groups[1].Value } | Select-Object -Unique)
            if (-not $cudaIds.Count) {
                throw 'T57 CUDA control did not select CUDA hardware frames.'
            }
            foreach ($id in $cudaIds) {
                $counterPattern = '\[jpeg2000_nvjpeg @ ' + [regex]::Escape($id) +
                    '\] nvjpeg2k: transfer counters:'
                if ([regex]::IsMatch($run.Stderr, $counterPattern)) {
                    throw "T57 CUDA decoder $id performed DtoH or CPU packing."
                }
            }
        } elseif ($run.Stderr -notmatch 'nvjpeg2k: transfer counters:.*DtoH calls=[1-9]') {
            throw "T57 $($case.Name) did not exercise the system-memory output path."
        }

        $stats = Get-T57IntervalStats $run.Stderr
        if ($stats.Enters -lt $frames) {
            throw "T57 $($case.Name) recorded $($stats.Enters) decode intervals, fewer than the $frames output frames requested."
        }
        if ($stats.MaxConcurrent -lt $case.MinimumConcurrent -or
            ($null -ne $case.MaximumConcurrent -and $stats.MaxConcurrent -gt $case.MaximumConcurrent)) {
            throw "T57 $($case.Name) observed max concurrency $($stats.MaxConcurrent); expected $($case.MinimumConcurrent)..$($case.MaximumConcurrent)."
        }
        $results.Add([pscustomobject]@{
            Name = $case.Name
            Threads = $case.Threads
            OutputPath = if ($case.Cuda) { 'CUDA' } else { 'system-memory' }
            DecodeIntervals = $stats.Enters
            MaxConcurrent = $stats.MaxConcurrent
            Log = $run.StderrPath
        })
        Write-Output "T57 $($case.Name): intervals=$($stats.Enters) max_concurrent=$($stats.MaxConcurrent) PASS"
    }

    $report = [pscustomobject]@{
        Test = 'T57'
        CapturedAt = [DateTimeOffset]::Now.ToString('o')
        Input = $sample
        Results = @($results)
    }
    $jsonPath = Join-Path $outputRoot 'latest.json'
    $report | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $jsonPath -Encoding UTF8
    Write-Output 'T57 PASS: system-memory frame decoding overlaps; single-thread and CUDA controls passed.'
    Write-Output "T57 report: $jsonPath"
    $global:LASTEXITCODE = 0
}
finally {
    $env:PATH = $oldPath
}
