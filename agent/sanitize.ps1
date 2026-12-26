param(
    [ValidateSet('memcheck', 'racecheck', 'synccheck', 'initcheck', 'All')]
    [string]$Tool = 'memcheck',
    [ValidateSet('Sanitizer', 'ThreadIds')]
    [string]$Mode = 'Sanitizer',
    [string]$InputPath = 'R:\samples\jpeg2000\test_12bit.mkv',
    [ValidateSet(1, 4)] [int]$Threads = 4,
    [ValidateRange(1, 10000)] [int]$Frames = 120,
    [ValidateSet('Cuda', 'None')] [string]$Hw = 'Cuda',
    [switch]$LeakCheck,
    [string]$Report = ''
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $root 'tests\test_process.ps1')
$resultRoot = Join-Path $root 'tests\results\sanitizer'
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
if (-not $Report) { $Report = Join-Path $resultRoot $stamp }
$Report = [IO.Path]::GetFullPath($Report)
$stage = Join-Path 'R:\tmp' ("sanitize-{0}" -f [guid]::NewGuid().ToString('N'))
$ffmpegSource = Join-Path $root 'install\bin\ffmpeg.exe'
$runtimeSource = Join-Path $root 'install\bin'
$runtimeBin = Join-Path $root 'msys64\ucrt64\bin'
$oldPath = $env:PATH
$oldFault = [Environment]::GetEnvironmentVariable('NVJ2K_FI', 'Process')
$summary = [Collections.Generic.List[object]]::new()
$script:overallExit = 0

function Find-ComputeSanitizer {
    $relativePaths = @('bin\compute-sanitizer.exe', 'compute-sanitizer\compute-sanitizer.exe')
    if ($env:CUDA_PATH) {
        foreach ($relativePath in $relativePaths) {
            $candidate = Join-Path $env:CUDA_PATH $relativePath
            if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
        }
    }
    $toolkitRoot = 'C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA'
    if (Test-Path -LiteralPath $toolkitRoot -PathType Container) {
        foreach ($cudaVersion in (Get-ChildItem -LiteralPath $toolkitRoot -Directory | Sort-Object Name -Descending)) {
            foreach ($relativePath in $relativePaths) {
                $candidate = Join-Path $cudaVersion.FullName $relativePath
                if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
            }
        }
    }
    $command = Get-Command 'compute-sanitizer.exe' -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    return $null
}

if ($Mode -eq 'Sanitizer') {
    $sanitizer = Find-ComputeSanitizer
    if (-not $sanitizer) {
        Write-Output 'ERROR: compute-sanitizer.exe was not found. Install the Compute Sanitizer component from the NVIDIA CUDA Toolkit, set CUDA_PATH, or add its bin directory to PATH.'
        exit 2
    }
    if ($LeakCheck -and $Tool -ne 'memcheck') {
        throw '-LeakCheck is supported only with -Tool memcheck'
    }
} elseif (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll")) {
    Write-Output 'SANITIZER SKIP: NVIDIA CUDA driver runtime (nvcuda.dll) was not detected for ThreadIds mode.'
    exit 0
}

if (-not (Test-Path -LiteralPath $InputPath -PathType Leaf)) { throw "Input file not found: $InputPath" }
New-Item -ItemType Directory -Path $Report -Force | Out-Null
New-Item -ItemType Directory -Path $stage -Force | Out-Null
$baseDlls = @(Get-ChildItem -LiteralPath $runtimeSource -Filter '*.dll' -File)
if ($baseDlls.Count -eq 0) { throw "No FFmpeg runtime DLLs are installed in $runtimeSource" }
Copy-Item -LiteralPath $baseDlls.FullName -Destination $stage -Force
Copy-Item -LiteralPath $ffmpegSource -Destination (Join-Path $stage 'ffmpeg.exe') -Force
$env:PATH = "$stage;$runtimeBin;$runtimeSource;$oldPath"

try {
    if ($Mode -eq 'ThreadIds') {
        $build = Join-Path $PSScriptRoot 'build_fault_injection.ps1'
        & $build -Mode ThreadIds | ForEach-Object { Write-Output $_ }
        if ($LASTEXITCODE -ne 0) { throw "ThreadIds FI DLL build failed with exit code $LASTEXITCODE" }
        $faultDll = Join-Path $root 'tests\results\fault_injection\bin\avcodec-63.dll'
        if (-not (Test-Path -LiteralPath $faultDll -PathType Leaf)) { throw "ThreadIds FI DLL was not created: $faultDll" }
        Copy-Item -LiteralPath $faultDll -Destination (Join-Path $stage 'avcodec-63.dll') -Force
        $env:NVJ2K_FI = 'thread_ids:0:1'
        $frameHash = Join-Path $Report 'thread_ids.framemd5'
        $stdout = Join-Path $Report 'thread_ids.stdout.log'
        $stderr = Join-Path $Report 'thread_ids.stderr.log'
        $arguments = @('-nostdin', '-hide_banner', '-loglevel', 'info', '-threads', "$Threads",
            '-c:v', 'jpeg2000_nvjpeg')
        if ($Hw -eq 'Cuda') { $arguments += @('-hwaccel', 'cuda') }
        $arguments += @('-i', ('"' + $InputPath + '"'), '-frames:v', "$Frames",
            '-f', 'framemd5', '-y', ('"' + $frameHash + '"'))
        $process = Start-HiddenTestProcess -FilePath (Join-Path $stage 'ffmpeg.exe') `
            -WorkingDirectory $stage -Arguments $arguments -Stdout $stdout -Stderr $stderr
        $exitCode = Wait-TestExit $process 300
        $logText = ((Get-Content -LiteralPath $stdout -Raw -ErrorAction SilentlyContinue),
                    (Get-Content -LiteralPath $stderr -Raw -ErrorAction SilentlyContinue)) -join "`n"
        $events = @([regex]::Matches($logText, 'NVJ2K_FI thread_ids event=([^ ]+) ctx=(0x)?([0-9a-fA-F]+) tid=(\d+)') | ForEach-Object {
            [pscustomobject]@{ event = $_.Groups[1].Value; context = $_.Groups[3].Value; tid = $_.Groups[4].Value }
        })
        $decodeContexts = @($events | Where-Object event -eq 'decode' | Select-Object -ExpandProperty context -Unique)
        $decodeIds = @($events | Where-Object event -eq 'decode' | Select-Object -ExpandProperty tid -Unique)
        $allocatorEvents = @($events | Where-Object event -in @('nv_dev_malloc', 'nv_dev_free', 'nv_pinned_malloc', 'nv_pinned_free'))
        $callbackState = @{}
        $mismatches = [Collections.Generic.List[object]]::new()
        $unscopedCallbacks = 0
        $scopedCallbacks = 0
        foreach ($event in $events) {
            if ($event.event -eq 'decode') {
                $callbackState[$event.context] = [pscustomobject]@{ phase = 'decode'; tid = $event.tid }
            } elseif ($event.event -eq 'decode_end') {
                $callbackState.Remove($event.context)
            } elseif ($event.event -eq 'destroy') {
                $callbackState[$event.context] = [pscustomobject]@{ phase = 'destroy'; tid = $event.tid }
            } elseif ($event.event -eq 'destroy_end') {
                $callbackState.Remove($event.context)
            } elseif ($event.event -in @('nv_dev_malloc', 'nv_dev_free', 'nv_pinned_malloc', 'nv_pinned_free')) {
                if (-not $callbackState.ContainsKey($event.context)) {
                    $unscopedCallbacks++
                } else {
                    $scopedCallbacks++
                    if ($callbackState[$event.context].tid -ne $event.tid) {
                        $mismatches.Add([pscustomobject]@{
                            event = $event.event; context = $event.context; callback_tid = $event.tid
                            phase = $callbackState[$event.context].phase; expected_tid = $callbackState[$event.context].tid
                        })
                    }
                }
            }
        }
        $framesOut = if (Test-Path -LiteralPath $frameHash) { @(Select-String -Path $frameHash -Pattern '^0,').Count } else { 0 }
        $passed = $exitCode -eq 0 -and $framesOut -gt 0 -and $decodeIds.Count -gt 0 -and
            $scopedCallbacks -gt 0 -and $mismatches.Count -eq 0
        $summary.Add([pscustomobject]@{
            mode = 'ThreadIds'; requested_threads = $Threads; hw = $Hw
            exit_code = $exitCode; frames_output = $framesOut
            decode_contexts = $decodeContexts; decode_thread_ids = $decodeIds
            allocator_events = $allocatorEvents.Count
            allocator_events_in_decode_or_destroy = $scopedCallbacks
            allocator_contexts = @($allocatorEvents | Select-Object -ExpandProperty context -Unique)
            allocator_events_before_decode = $unscopedCallbacks
            allocator_thread_mismatch_examples = @($mismatches | Select-Object -First 10)
            allocator_thread_mismatches = $mismatches.Count
            result = if ($passed) { 'PASS' } else { 'FAIL' }
            stdout = $stdout; stderr = $stderr; framemd5 = $frameHash
        })
        if ($passed) { $script:overallExit = 0 } else { $script:overallExit = 1 }
    } else {
        $toolsToRun = if ($Tool -eq 'All') { @('memcheck', 'racecheck', 'synccheck', 'initcheck') } else { @($Tool) }
        foreach ($toolName in $toolsToRun) {
            $stdout = Join-Path $Report "$toolName.stdout.log"
            $stderr = Join-Path $Report "$toolName.stderr.log"
            $frameHash = Join-Path $Report "$toolName.framemd5"
            $arguments = @('--tool', $toolName, '--error-exitcode', '99', (Join-Path $stage 'ffmpeg.exe'),
                '-nostdin', '-hide_banner', '-loglevel', 'info', '-threads', "$Threads", '-c:v', 'jpeg2000_nvjpeg')
            if ($LeakCheck -and $toolName -eq 'memcheck') {
                $arguments = @('--tool', $toolName, '--leak-check', 'full', '--error-exitcode', '99',
                    (Join-Path $stage 'ffmpeg.exe'), '-nostdin', '-hide_banner', '-loglevel', 'info',
                    '-threads', "$Threads", '-c:v', 'jpeg2000_nvjpeg')
            }
            if ($Hw -eq 'Cuda') { $arguments += @('-hwaccel', 'cuda') }
            $arguments += @('-i', ('"' + $InputPath + '"'), '-frames:v', "$Frames",
                '-f', 'framemd5', '-y', ('"' + $frameHash + '"'))
            $process = Start-HiddenTestProcess -FilePath $sanitizer -WorkingDirectory $stage `
                -Arguments $arguments -Stdout $stdout -Stderr $stderr
            $exitCode = Wait-TestExit $process 1800
            $logText = ((Get-Content -LiteralPath $stdout -Raw -ErrorAction SilentlyContinue),
                        (Get-Content -LiteralPath $stderr -Raw -ErrorAction SilentlyContinue)) -join "`n"
            $errorMatches = [regex]::Matches($logText,
                '(?im)ERROR SUMMARY:\s*(\d+)\s+(?:error|errors)\b(?!\s+were\s+not\s+printed)')
            $errorCount = if ($errorMatches.Count) { [int]$errorMatches[$errorMatches.Count - 1].Groups[1].Value } else { $null }
            if ($null -eq $errorCount -and $toolName -eq 'racecheck') {
                $raceSummary = [regex]::Match($logText,
                    '(?im)RACECHECK SUMMARY:\s*(\d+)\s+hazards displayed\s*\((\d+)\s+errors?,\s*(\d+)\s+warnings?\)')
                if ($raceSummary.Success) {
                    $errorCount = [int]$raceSummary.Groups[2].Value
                }
            }
            $framesOut = if (Test-Path -LiteralPath $frameHash) { @(Select-String -Path $frameHash -Pattern '^0,').Count } else { 0 }
            $passed = $null -ne $errorCount -and $errorCount -eq 0 -and $exitCode -eq 0 -and $framesOut -eq $Frames
            $resultName = if ($null -eq $errorCount) { 'UNPARSEABLE' } elseif ($errorCount -gt 0 -or $exitCode -ne 0) { 'ERRORS' } elseif ($framesOut -ne $Frames) { 'INCOMPLETE' } else { 'PASS' }
            $summary.Add([pscustomobject]@{
                mode = 'Sanitizer'; tool = $toolName; threads = $Threads; hw = $Hw
                leak_check = [bool]($LeakCheck -and $toolName -eq 'memcheck')
                exit_code = $exitCode; error_summary = $errorCount
                frames_output = $framesOut; frames_requested = $Frames
                result = $resultName; stdout = $stdout; stderr = $stderr; framemd5 = $frameHash
            })
            if (-not $passed) { $script:overallExit = 1 }
        }
    }
} catch {
    Write-Output "Sanitizer execution failed: $($_.Exception.Message)"
    $script:overallExit = 3
} finally {
    [Environment]::SetEnvironmentVariable('NVJ2K_FI', $oldFault, 'Process')
    $env:PATH = $oldPath
    $resolvedStage = (Resolve-Path -LiteralPath $stage -ErrorAction SilentlyContinue)
    if ($resolvedStage -and $resolvedStage.ProviderPath.StartsWith('R:\tmp\', [StringComparison]::OrdinalIgnoreCase)) {
        Remove-Item -LiteralPath $resolvedStage.ProviderPath -Recurse -Force -ErrorAction SilentlyContinue
    }
}

$reportObject = [pscustomobject]@{
    schema = 1; generated_utc = [DateTime]::UtcNow.ToString('o')
    mode = $Mode; requested_tool = $Tool; input = (Resolve-Path -LiteralPath $InputPath).Path
    input_sha256 = (Get-FileHash -LiteralPath $InputPath -Algorithm SHA256).Hash.ToLowerInvariant()
    threads = $Threads; frames = $Frames; hardware = $Hw
    memory_check_mode = if ($Mode -eq 'ThreadIds') { 'FI DLL GetCurrentThreadId event logging' } else { 'NVIDIA Compute Sanitizer' }
    leak_check = [bool]$LeakCheck
    results = @($summary)
}
$reportObject | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $Report 'report.json') -Encoding utf8
$md = @('# JPEG 2000 Sanitizer Results', '', "Generated (UTC): $($reportObject.generated_utc)",
    "Mode: $Mode; input: ``$InputPath``", "Hardware: $Hw; threads: $Threads; frames: $Frames", '',
    '| Check | Exit | Errors | Frames | Result |', '|---|---:|---:|---:|---|')
foreach ($result in $summary) {
    $label = if ($result.tool) { $result.tool } else { 'ThreadIds' }
    if ($result.leak_check) { $label += ' (leak-check full)' }
    $errorText = if ($null -ne $result.error_summary) { $result.error_summary } else { 'n/a' }
    $md += "| $label | $($result.exit_code) | $errorText | $($result.frames_output) | $($result.result) |"
}
$md += ''
if ($Mode -eq 'Sanitizer' -and @($summary | Where-Object { $null -eq $_.error_summary }).Count -eq @($summary).Count) {
    $md += 'No sanitizer ERROR SUMMARY was parsed; this run does not establish a clean result.'
}
$md -join "`n" | Set-Content -LiteralPath (Join-Path $Report 'report.md') -Encoding utf8
Write-Output "Sanitizer report: $Report\report.md"
if ($Mode -eq 'Sanitizer') { exit ([Math]::Max(0, [Math]::Min(3, $script:overallExit))) }
if ($null -eq $script:overallExit) { exit 3 }
exit $script:overallExit
