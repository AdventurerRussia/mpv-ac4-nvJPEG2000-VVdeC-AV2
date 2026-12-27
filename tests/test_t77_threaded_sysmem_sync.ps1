$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
. (Join-Path $root 'agent\env.ps1')

[Threading.Thread]::CurrentThread.CurrentCulture = [Globalization.CultureInfo]::InvariantCulture
[Threading.Thread]::CurrentThread.CurrentUICulture = [Globalization.CultureInfo]::InvariantCulture

$decoderSource = Join-Path $root 'src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c'
$ffmpeg = Join-Path $root 'install\bin\ffmpeg.exe'
$sample = Join-Path $root 'samples\jpeg2000\test_4k_30s.mkv'
$resultRoot = Join-Path $PSScriptRoot 'results\nvjpeg2k_threaded_sysmem_sync'
$frames = 24
$oldPath = $env:PATH

foreach ($path in @($decoderSource, $ffmpeg, $sample)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "T77 required input is missing: $path"
    }
}

# This is the source contract for the regression fixed in v3.2.6. Frame
# threaded system-memory output must use the two-phase completion path. A
# runtime smoke alone can miss this when a short sample happens to finish
# before the WDDM copy queue becomes saturated.
$sourceText = [IO.File]::ReadAllText($decoderSource)
$singleSyncPattern = 'int\s+sysmem_single_sync\s*=\s*!use_hw\s*&&\s*!\(avctx->active_thread_type\s*&\s*FF_THREAD_FRAME\s*\)\s*;'
if ($sourceText -notmatch $singleSyncPattern) {
    throw 'T77 synchronization contract failed: system-memory frame threading is not excluded from the two-phase path.'
}
$guardCount = [regex]::Matches($sourceText, 'if\s*\(sysmem_single_sync\)\s*\{').Count
if ($guardCount -lt 2) {
    throw "T77 synchronization contract failed: expected both completion guards, found $guardCount."
}

if (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll" -PathType Leaf)) {
    Write-Output 'T77 SKIP: NVIDIA CUDA driver is unavailable.'
    $global:LASTEXITCODE = 0
    return
}

New-Item -ItemType Directory -Path $resultRoot -Force | Out-Null
$stdoutPath = Join-Path $resultRoot 'latest.out'
$stderrPath = Join-Path $resultRoot 'latest.err'
$env:PATH = (Join-Path $root 'install\bin') + ';' + $oldPath
try {
    $arguments = @(
        '-hide_banner', '-loglevel', 'debug', '-nostats', '-benchmark',
        '-threads:v', '4', '-c:v', 'jpeg2000_nvjpeg', '-i', ('"' + $sample + '"'),
        '-frames:v', "$frames", '-an', '-progress', 'pipe:1', '-f', 'null', 'NUL'
    )
    $process = Start-HiddenTestProcess -FilePath $ffmpeg -WorkingDirectory (Split-Path -Parent $ffmpeg) `
        -Arguments $arguments -Stdout $stdoutPath -Stderr $stderrPath
    $exitCode = Wait-TestExit $process 180
    $stdout = Get-Content -Raw -LiteralPath $stdoutPath
    $stderr = Get-Content -Raw -LiteralPath $stderrPath
    if ($exitCode -ne 0) {
        if ($stderr -match 'cuInit failed \((100|35)\)|CUDA device \d+ is not available \((100|35)\)') {
            Write-Output 'T77 SKIP: NVIDIA CUDA driver is present but no usable CUDA device is available.'
            $global:LASTEXITCODE = 0
            return
        }
        throw "T77 decode failed with exit code $exitCode; see $stderrPath"
    }
    if ($stdout -notmatch "(?m)^frame=\s*$frames\s*$" -or
        $stdout -notmatch '(?m)^progress=end\s*$') {
        throw "T77 did not decode exactly $frames frames. See $stdoutPath"
    }
    if ($stderr -notmatch 'nvjpeg2k: transfer counters:.*DtoH calls=[1-9]') {
        throw 'T77 did not exercise the system-memory DtoH output path.'
    }
    $enters = [regex]::Matches($stderr, '\[jpeg2000_nvjpeg @ [^\]]+\] nvjpeg2k: frame decode enter').Count
    $leaves = [regex]::Matches($stderr, '\[jpeg2000_nvjpeg @ [^\]]+\] nvjpeg2k: frame decode leave').Count
    if ($enters -lt $frames -or $leaves -ne $enters) {
        throw "T77 found unbalanced frame completion intervals: enters=$enters leaves=$leaves."
    }
    $report = [pscustomobject]@{
        Test = 'T77'
        CapturedAt = [DateTimeOffset]::Now.ToString('o')
        Input = $sample
        Frames = $frames
        Threads = 4
        DecodeIntervals = $enters
        DtoHConfirmed = $true
        SourceContract = 'PASS'
        Stdout = $stdoutPath
        Stderr = $stderrPath
    }
    $report | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $resultRoot 'latest.json') -Encoding UTF8
    Write-Output "T77 PASS: frame-threaded system-memory synchronization contract and runtime path passed ($enters intervals, DtoH confirmed)."
    Write-Output "T77 report: $(Join-Path $resultRoot 'latest.json')"
    $global:LASTEXITCODE = 0
}
finally {
    $env:PATH = $oldPath
}
