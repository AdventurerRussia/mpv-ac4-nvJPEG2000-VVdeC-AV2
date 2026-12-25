param(
    [switch]$Release,
    [switch]$RequireNvidia,
    [string]$ReportPath = ''
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'env.ps1')

$checks = @()
$requiredFailures = 0

function Add-Check {
    param(
        [Parameter(Mandatory)][string]$Name,
        [Parameter(Mandatory)][bool]$Passed,
        [Parameter(Mandatory)][string]$Details,
        [bool]$Required = $true
    )

    $state = if ($Passed) { 'PASS' } elseif ($Required) { 'FAIL' } else { 'WARN' }
    $color = switch ($state) {
        'PASS' { 'Green' }
        'FAIL' { 'Red' }
        default { 'Yellow' }
    }
    Write-Host ('[{0}] {1}: {2}' -f $state, $Name, $Details) -ForegroundColor $color
    $script:checks += [PSCustomObject]@{
        Name     = $Name
        State    = $state
        Passed   = $Passed
        Required = $Required
        Details  = $Details
    }
    if (-not $Passed -and $Required) {
        $script:requiredFailures++
    }
}

function Check-Path {
    param(
        [Parameter(Mandatory)][string]$Name,
        [Parameter(Mandatory)][string]$Path,
        [bool]$Required = $true
    )

    $exists = Test-Path -LiteralPath $Path
    $details = if ($exists) { $Path } else { "missing: $Path" }
    Add-Check $Name $exists $details $Required
}

function Check-Command {
    param(
        [Parameter(Mandatory)][string]$Name,
        [Parameter(Mandatory)][string]$CommandName,
        [bool]$Required = $true
    )

    $command = Get-Command $CommandName -ErrorAction SilentlyContinue |
        Select-Object -First 1
    $path = $null
    if ($command) {
        $path = if ($command.Source) { $command.Source } else { $command.Path }
    }
    Add-Check $Name ($null -ne $path) ($(if ($path) { $path } else { "not found: $CommandName" })) $Required
}

function Get-NewestFileTimeUtc {
    param([string[]]$Paths)

    $newest = [DateTime]::MinValue.ToUniversalTime()
    foreach ($path in $Paths) {
        if (Test-Path -LiteralPath $path -PathType Leaf) {
            $time = (Get-Item -LiteralPath $path -Force).LastWriteTimeUtc
            if ($time -gt $newest) { $newest = $time }
        }
    }
    return $newest
}

function Invoke-GitRead {
    param(
        [Parameter(Mandatory)][string]$Repository,
        [Parameter(Mandatory)][string[]]$Arguments
    )

    $output = @(& git '-c' ("safe.directory={0}" -f $Repository) '-C' $Repository @Arguments 2>&1)
    [PSCustomObject]@{
        Output = $output
        Code   = $LASTEXITCODE
    }
}

Write-Host '=== Development environment doctor ===' -ForegroundColor Cyan
Write-Host ("Project: {0}" -f $projectRoot)
Write-Host ("Drive:   {0}" -f $env:MPV_AC4_DRIVE_ROOT)

Check-Path 'R: project marker' 'R:\agent\env.ps1'
Check-Path 'MSYS2 bash' 'R:\msys64\usr\bin\bash.exe'
Check-Path 'UCRT64 gcc' 'R:\msys64\ucrt64\bin\gcc.exe'
Check-Path 'UCRT64 Python' 'R:\msys64\ucrt64\bin\python.exe'
Check-Path 'UCRT64 objdump' 'R:\msys64\ucrt64\bin\objdump.exe'
Check-Path 'current mpv build tree' 'R:\mpv-build-cuda-short'
Check-Path 'FFmpeg source tree' 'R:\src\ffmpeg-upstream'
Check-Path 'mpv source tree' 'R:\src\mpv'
Check-Path 'test corpus' 'R:\tests'
Check-Path 'runtime DLL directory' 'R:\install\bin'
Check-Path 'portable player directory' 'R:\MPV PLAYER AC-4'
Check-Path 'temporary directory' 'R:\tmp'

$requiredRuntime = @('ffmpeg.exe', 'ffprobe.exe', 'avcodec-63.dll', 'avutil-61.dll')
foreach ($name in $requiredRuntime) {
    Check-Path ("runtime $name") (Join-Path 'R:\install\bin' $name)
}

Check-Command 'PowerShell' 'powershell.exe'
Check-Command 'Git' 'git.exe'
$sevenZip = @(
    (Get-Command '7z.exe' -ErrorAction SilentlyContinue).Source,
    (Get-Command '7z' -ErrorAction SilentlyContinue).Source,
    (Get-Command '7zz.exe' -ErrorAction SilentlyContinue).Source,
    (Get-Command '7zz' -ErrorAction SilentlyContinue).Source,
    'C:\Program Files\7-Zip\7z.exe',
    'C:\Program Files\7-Zip\7zz.exe'
) | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) } |
    Select-Object -First 1
Add-Check '7-Zip' ($null -ne $sevenZip) ($(if ($sevenZip) { $sevenZip } else { '7-Zip executable not found' })) $Release
Check-Command 'NVIDIA SMI' 'nvidia-smi.exe' $RequireNvidia

$nvcudaPath = Join-Path $env:SystemRoot 'System32\nvcuda.dll'
Check-Path 'NVIDIA CUDA driver' $nvcudaPath $RequireNvidia

$runtimeDlls = @()
if (Test-Path -LiteralPath 'R:\install\bin') {
    $runtimeDlls = @(Get-ChildItem -LiteralPath 'R:\install\bin' -Filter '*.dll' -File -Force)
}
Add-Check 'runtime DLL inventory' ($runtimeDlls.Count -gt 0) ("{0} DLL(s) in R:\install\bin" -f $runtimeDlls.Count)

$repositories = @(
    [PSCustomObject]@{ Name = 'FFmpeg'; Path = 'R:\src\ffmpeg-upstream' },
    [PSCustomObject]@{ Name = 'mpv'; Path = 'R:\src\mpv' },
    [PSCustomObject]@{ Name = 'release mirror'; Path = (Join-Path $projectRoot 'mpv-ac4-repo') }
)

foreach ($repository in $repositories) {
    $gitMarker = Join-Path $repository.Path '.git'
    if (-not (Test-Path -LiteralPath $gitMarker)) {
        Add-Check ("$($repository.Name) repository") $false "missing: $($repository.Path)"
        continue
    }

    $head = Invoke-GitRead $repository.Path @('log', '-1', '--oneline')
    $branch = Invoke-GitRead $repository.Path @('branch', '--show-current')
    $status = Invoke-GitRead $repository.Path @('status', '--short')
    $readable = $head.Code -eq 0 -and $branch.Code -eq 0 -and $status.Code -eq 0
    Add-Check ("$($repository.Name) Git access") $readable ($(if ($readable) { $repository.Path } else { 'git read failed' }))

    if ($readable) {
        $branchName = (($branch.Output | Select-Object -First 1).ToString()).Trim()
        $dirty = @($status.Output | Where-Object { $_ -and $_.ToString().Trim() })
        $dirtyDetails = if ($dirty.Count -eq 0) { "clean, branch $branchName" } else { "dirty: $($dirty.Count) change(s), branch $branchName" }
        Add-Check ("$($repository.Name) working tree clean") ($dirty.Count -eq 0) $dirtyDetails $false
    }
}

# A stale deployed DLL is one of the easiest ways to test the wrong decoder.
# This is advisory because an intentional source/build gap is normal while
# editing, but the warning makes that gap visible before a test run.
$nvjpegInputs = @(
    'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c',
    'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2k_loader.h',
    'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2k_pack.h',
    'R:\src\ffmpeg-upstream\libavutil\hwcontext_cuda.c'
)
$nvjpegDll = 'R:\install\bin\avcodec-63.dll'
if ((Test-Path -LiteralPath $nvjpegDll -PathType Leaf) -and (@($nvjpegInputs | Where-Object { Test-Path -LiteralPath $_ }).Count -gt 0)) {
    $sourceTime = Get-NewestFileTimeUtc $nvjpegInputs
    $dllTime = (Get-Item -LiteralPath $nvjpegDll -Force).LastWriteTimeUtc
    $fresh = $sourceTime -le $dllTime
    Add-Check 'nvJPEG2000 runtime freshness' $fresh ($(if ($fresh) {
        "avcodec DLL is newer than decoder inputs"
    } else {
        "decoder input is newer than avcodec DLL (source=$sourceTime, dll=$dllTime)"
    })) $false
}

$mpvInputs = @(
    'R:\src\mpv\video\decode\vd_lavc.c',
    'R:\src\mpv\video\out\hwdec\hwdec_cuda.c',
    'R:\src\mpv\video\out\hwdec\hwdec_cuda_d3d11.c',
    'R:\src\mpv\player\nvapi_pstate.c',
    'R:\src\mpv\options\options.c'
)
$mpvExe = 'R:\mpv-build-cuda-short\mpv.exe'
if (Test-Path -LiteralPath $mpvExe -PathType Leaf) {
    $sourceTime = Get-NewestFileTimeUtc $mpvInputs
    $exeTime = (Get-Item -LiteralPath $mpvExe -Force).LastWriteTimeUtc
    $fresh = $sourceTime -eq [DateTime]::MinValue.ToUniversalTime() -or $sourceTime -le $exeTime
    Add-Check 'mpv build freshness' $fresh ($(if ($fresh) {
        'mpv executable is newer than tracked integration inputs'
    } else {
        "mpv source input is newer than mpv.exe (source=$sourceTime, exe=$exeTime)"
    })) $false
}

$strayTestExes = @(Get-ChildItem -LiteralPath 'R:\tests' -Filter '*.exe' -File -ErrorAction SilentlyContinue)
Add-Check 'no stray test EXEs in R:\tests' ($strayTestExes.Count -eq 0) ($(if ($strayTestExes.Count -eq 0) {
    '0 .exe files in R:\tests'
} else {
    "$($strayTestExes.Count) stray .exe file(s) in R:\tests (cache belongs in R:\tmp\test-bin-cache)"
})) $false

$binCache = 'R:\tmp\test-bin-cache'
$staleTests = @()
foreach ($source in @(Get-ChildItem -LiteralPath 'R:\tests' -Filter 'test_t*.c' -File -ErrorAction SilentlyContinue |
    Where-Object { $_.BaseName -ne 'test_t71_cuda_d3d11_defects' })) {
    $exe = Join-Path $binCache ($source.BaseName + '.exe')
    if (-not (Test-Path -LiteralPath $exe -PathType Leaf) -or
        $source.LastWriteTimeUtc -gt (Get-Item -LiteralPath $exe -Force).LastWriteTimeUtc) {
        $staleTests += $source.BaseName
    }
}
Add-Check 'compiled C test cache' ($staleTests.Count -eq 0) ($(if ($staleTests.Count -eq 0) {
    "all C test binaries are current in $binCache"
} else {
    "$($staleTests.Count) stale/missing C test binary(ies) in $binCache (auto-compiled on next run)"
})) $false

$passedCount = @($checks | Where-Object { $_.Passed }).Count
$warningCount = @($checks | Where-Object { $_.State -eq 'WARN' }).Count
Write-Host ('Doctor result: {0}/{1} checks passed, {2} warning(s).' -f $passedCount, $checks.Count, $warningCount) -ForegroundColor $(if ($requiredFailures -eq 0) { 'Green' } else { 'Red' })

if ($ReportPath) {
    $reportDirectory = Split-Path -Parent $ReportPath
    if ($reportDirectory) {
        New-Item -ItemType Directory -Path $reportDirectory -Force | Out-Null
    }
    [PSCustomObject]@{
        GeneratedAtUtc = (Get-Date).ToUniversalTime().ToString('o')
        ProjectRoot    = $projectRoot
        DriveRoot      = $env:MPV_AC4_DRIVE_ROOT
        Passed         = ($requiredFailures -eq 0)
        Checks         = @($checks)
    } | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $ReportPath -Encoding UTF8
    Write-Host ("Report: {0}" -f $ReportPath)
}

if ($requiredFailures -gt 0) {
    exit 1
}
exit 0
