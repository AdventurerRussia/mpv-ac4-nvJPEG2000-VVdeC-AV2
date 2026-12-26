param(
    [ValidateSet('Doctor', 'Status', 'Test', 'QuickNvjpeg', 'IterateNvjpeg', 'Changed')]
    [string]$Task = 'Doctor',
    [string]$OnlyTests = '',
    [switch]$ForceRecompileTests,
    [switch]$CleanTestCache,
    [switch]$ForceRecompileBuild,
    [switch]$IncludeSamples,
    [switch]$NoBuild,
    [ValidateSet('Ffmpeg', 'Player', 'Both')]
    [string]$SmokeTarget = 'Both',
    [ValidateRange(1, 60)] [int]$SmokeSeconds = 2,
    [ValidateRange(1, 240)] [int]$SmokeFrames = 6,
    [switch]$PlayerGpu,
    [switch]$KeepLogs,
    [switch]$NoTranscript
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'env.ps1')

$doctor = Join-Path $PSScriptRoot 'doctor.ps1'
$status = Join-Path $PSScriptRoot 'git_status_all.ps1'
$runner = Join-Path $PSScriptRoot 'run_all_tests.ps1'
$samples = Join-Path $PSScriptRoot 'test_samples_nvjpeg.ps1'
$fastNvjpeg = Join-Path $PSScriptRoot 'fast_rebuild_nvjpeg.ps1'
$iterateNvjpeg = Join-Path $PSScriptRoot 'iterate_nvjpeg.ps1'
$msys = Join-Path $PSScriptRoot 'msys.ps1'
$dllAudit = Join-Path $PSScriptRoot 'verify_runtime_dlls.ps1'

$logDirectory = Join-Path $projectRoot 'logs\dev'
New-Item -ItemType Directory -Path $logDirectory -Force | Out-Null
$stamp = (Get-Date).ToString('yyyyMMdd_HHmmss')
$transcriptPath = Join-Path $logDirectory ("dev_{0}_{1}.log" -f $stamp, $Task.ToLowerInvariant())
$transcriptStarted = $false

function Invoke-ProjectScript {
    param(
        [Parameter(Mandatory)][string]$Path,
        [string[]]$Arguments = @()
    )

    Write-Host ("`n=== {0} {1} ===" -f [IO.Path]::GetFileName($Path), ($Arguments -join ' ')) -ForegroundColor Cyan
    $powershell = (Get-Command powershell.exe -ErrorAction Stop).Source
    & $powershell -NoProfile -ExecutionPolicy Bypass -File $Path @Arguments
    $code = $LASTEXITCODE
    if ($code -ne 0) {
        throw ("{0} failed with exit code {1}." -f $Path, $code)
    }
}

function Invoke-MsysCommand {
    param([Parameter(Mandatory)][string]$Command)
    Invoke-ProjectScript $msys @($Command)
}

function Get-ChangedFiles {
    param(
        [Parameter(Mandatory)][string]$Repository,
        [Parameter(Mandatory)][string]$Label
    )

    if (-not (Test-Path -LiteralPath (Join-Path $Repository '.git'))) {
        return @()
    }
    $lines = @(& git '-c' ("safe.directory={0}" -f $Repository) '-C' $Repository 'status' '--porcelain=v1' 2>&1)
    if ($LASTEXITCODE -ne 0) {
        throw "Could not read Git status for $Label."
    }
    $files = @()
    foreach ($line in $lines) {
        $text = $line.ToString()
        if ($text.Length -lt 4) { continue }
        $relative = $text.Substring(3).Trim()
        if ($relative -match ' -> ') { $relative = ($relative -split ' -> ')[-1].Trim() }
        if ($relative.StartsWith('"') -and $relative.EndsWith('"')) {
            $relative = $relative.Substring(1, $relative.Length - 2)
        }
        $files += [PSCustomObject]@{ Repository = $Label; RelativePath = $relative }
    }
    return $files
}

function Add-TestIds {
    param(
        [System.Collections.ArrayList]$List,
        [string[]]$Ids
    )
    foreach ($id in $Ids) {
        $normalized = $id.ToUpperInvariant()
        if ($List -notcontains $normalized) { [void]$List.Add($normalized) }
    }
}

function Get-AffectedPlan {
    $changed = @()
    $changed += Get-ChangedFiles 'R:\src\ffmpeg-upstream' 'FFmpeg'
    $changed += Get-ChangedFiles 'R:\src\mpv' 'mpv'
    $changed += Get-ChangedFiles (Join-Path $projectRoot 'mpv-ac4-repo') 'release mirror'

    $testIds = [Collections.ArrayList]::new()
    $buildFfmpeg = $false
    $buildFastNvjpeg = $false
    $buildMpv = $false
    $forceFullTests = $false
    $notes = [Collections.ArrayList]::new()

    foreach ($change in $changed) {
        $path = $change.RelativePath.Replace('\', '/').ToLowerInvariant()
        if ($change.Repository -eq 'FFmpeg') {
            if ($path -match 'libavcodec/nvjpeg2k(dec|_loader|_pack)\.(c|h)$') {
                $buildFastNvjpeg = $true
                Add-TestIds $testIds @('T12', 'T16', 'T17', 'T18', 'T19', 'T20', 'T21', 'T22', 'T23', 'T24', 'T28', 'T34', 'T36', 'T37', 'T40', 'T44', 'T45', 'T47', 'T48', 'T69', 'T70')
            } elseif ($path -match 'libavutil/hwcontext_cuda\.c') {
                $buildFfmpeg = $true
                Add-TestIds $testIds @('T21', 'T24', 'T34', 'T35', 'T36', 'T37', 'T40', 'T44', 'T45', 'T47', 'T48')
            } elseif ($path -match '^libav(codec|format|util|filter|swresample|swscale)/') {
                $buildFfmpeg = $true
                [void]$notes.Add("FFmpeg component change: $($change.RelativePath)")
            }
        } elseif ($change.Repository -eq 'mpv') {
            if ($path -match 'video/out/hwdec|video/decode|player/nvapi|options/options') {
                $buildMpv = $true
                Add-TestIds $testIds @('T25', 'T26', 'T29', 'T30', 'T31', 'T32', 'T33', 'T71', 'T72')
            } elseif ($path -match 'demux/') {
                $buildMpv = $true
                Add-TestIds $testIds @('T30')
            } else {
                $buildMpv = $true
                [void]$notes.Add("mpv source change: $($change.RelativePath)")
            }
        } elseif ($change.Repository -eq 'release mirror') {
            if ($path -match 'agent/run_all_tests\.ps1|tests/') {
                $forceFullTests = $true
            }
        }

        if ($path -match 'tests/test_t(\d{1,2})') {
            Add-TestIds $testIds @('T{0:D2}' -f [int]$Matches[1])
        } elseif ($path -match 'tests/jpeg2000_extended\.py') {
            Add-TestIds $testIds @('T35', 'T38', 'T39', 'T41', 'T42', 'T43')
        } elseif ($path -match 'tests/test_t48_cuda_format_matrix\.py') {
            Add-TestIds $testIds @('T48')
        }
    }

    # The fast path only relinks avcodec.  If hwcontext_cuda.c or another
    # FFmpeg component is also dirty, a complete FFmpeg rebuild is required;
    # never let the convenience path leave avutil/other DLLs stale.
    $useFastNvjpeg = $buildFastNvjpeg -and -not $buildFfmpeg
    if ($buildFastNvjpeg -and $buildFfmpeg) {
        [void]$notes.Add('nvJPEG2000 and another FFmpeg component changed; using the full FFmpeg rebuild.')
    }
    [PSCustomObject]@{
        Changed       = @($changed)
        TestIds       = @($testIds | Sort-Object { [int]$_.Substring(1) })
        BuildFfmpeg   = $buildFfmpeg
        BuildFastNvjpeg = $useFastNvjpeg
        BuildMpv      = $buildMpv
        ForceFullTests = $forceFullTests
        Notes         = @($notes)
    }
}

try {
    if (-not $NoTranscript) {
        Start-Transcript -LiteralPath $transcriptPath -Force | Out-Null
        $transcriptStarted = $true
    }

    Write-Host ("=== Developer workflow: {0} ===" -f $Task) -ForegroundColor Cyan

    switch ($Task) {
        'Doctor' {
            $reportPath = Join-Path $logDirectory 'doctor-latest.json'
            Invoke-ProjectScript $doctor @('-ReportPath', $reportPath)
            Invoke-ProjectScript $status
        }
        'Status' {
            Invoke-ProjectScript $status
        }
        'Test' {
            $arguments = @()
            if ($ForceRecompileTests) { $arguments += '-ForceRecompile' }
            if ($CleanTestCache) { $arguments += '-CleanTestCache' }
            if ($OnlyTests) { $arguments += @('-Only', $OnlyTests) }
            Invoke-ProjectScript $runner $arguments
            if ($IncludeSamples) { Invoke-ProjectScript $samples }
        }
        'QuickNvjpeg' {
            if (-not $NoBuild) {
                Invoke-ProjectScript $fastNvjpeg
            } else {
                Write-Warning 'QuickNvjpeg build step was explicitly skipped.'
            }
            $selection = if ($OnlyTests) {
                $OnlyTests
            } else {
                'T12,T16,T17,T18,T19,T20,T21,T22,T23,T24,T28,T34,T36,T37,T40,T44,T45,T69,T70'
            }
            $arguments = @('-Only', $selection)
            if ($ForceRecompileTests) { $arguments += '-ForceRecompile' }
            Invoke-ProjectScript $runner $arguments
            if ($IncludeSamples) { Invoke-ProjectScript $samples }
        }
        'IterateNvjpeg' {
            $arguments = @(
                '-Target', $SmokeTarget,
                '-EndSeconds', [string]$SmokeSeconds,
                '-Frames', [string]$SmokeFrames
            )
            if ($NoBuild) { $arguments += '-NoBuild' }
            if ($ForceRecompileBuild) { $arguments += '-ForceRecompile' }
            if ($PlayerGpu) { $arguments += '-PlayerGpu' }
            if ($KeepLogs) { $arguments += '-KeepLogs' }
            Invoke-ProjectScript $iterateNvjpeg $arguments
        }
        'Changed' {
            $plan = Get-AffectedPlan
            Write-Host ("Detected {0} changed file(s)." -f $plan.Changed.Count) -ForegroundColor Yellow
            foreach ($note in $plan.Notes) { Write-Warning $note }
            if ($plan.TestIds.Count) {
                Write-Host ("Affected test selection: {0}" -f ($plan.TestIds -join ', ')) -ForegroundColor Yellow
            }

            if (-not $NoBuild) {
                if ($plan.BuildFastNvjpeg) {
                    Invoke-ProjectScript $fastNvjpeg
                } elseif ($plan.BuildFfmpeg) {
                    Invoke-MsysCommand 'cd /r/src/ffmpeg-upstream && make -j$(nproc) && make install'
                }
                if ($plan.BuildMpv) {
                    Invoke-MsysCommand 'ninja -C /r/mpv-build-cuda-short'
                    Invoke-ProjectScript $dllAudit @('-BinaryPath', 'R:\mpv-build-cuda-short\mpv.exe')
                }
            } else {
                Write-Warning 'Changed build steps were explicitly skipped.'
            }

            $selection = if ($OnlyTests) { $OnlyTests } else { $plan.TestIds -join ',' }
            if ($plan.ForceFullTests -and -not $OnlyTests) {
                Write-Host 'The test runner itself changed; running the full suite.' -ForegroundColor Yellow
                $selection = ''
            }
            if ($selection) {
                $arguments = @('-Only', $selection)
                if ($ForceRecompileTests) { $arguments += '-ForceRecompile' }
                Invoke-ProjectScript $runner $arguments
            } elseif ($plan.ForceFullTests) {
                $arguments = @()
                if ($ForceRecompileTests) { $arguments += '-ForceRecompile' }
                Invoke-ProjectScript $runner $arguments
            } else {
                Write-Host 'No production test mapping was needed for the changed files.' -ForegroundColor Yellow
            }
            if ($IncludeSamples) { Invoke-ProjectScript $samples }
        }
    }

    Write-Host "`nDeveloper workflow completed successfully." -ForegroundColor Green
}
finally {
    if ($transcriptStarted) {
        Stop-Transcript | Out-Null
        Write-Host ("Transcript: {0}" -f $transcriptPath)
    }
}
