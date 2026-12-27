param(
    [string]$InputPath = 'R:\samples\jpeg2000\test_12bit_1min_144mbps.mkv',
    [ValidateRange(1, 1000)] [int]$Frames = 120,
    [string]$FaultDllPath = 'R:\tests\results\fault_injection\bin\avcodec-63.dll'
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')

$ffmpegSource = 'R:\install\bin\ffmpeg.exe'
$runtimeSource = 'R:\install\bin'
$runtimeBin = 'R:\msys64\ucrt64\bin'
$resultRoot = 'R:\tests\results\fault_injection'
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$resultDir = Join-Path $resultRoot "T61-$stamp"
$stage = Join-Path 'R:\tmp' ("t61-fi-{0}" -f [guid]::NewGuid().ToString('N'))
$oldPath = $env:PATH
$oldFault = [Environment]::GetEnvironmentVariable('NVJ2K_FI', 'Process')
$decoderSource = 'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c'
$caseResults = [Collections.Generic.List[object]]::new()
$failed = 0

function Write-Skip([string]$Reason) {
    Write-Output "T61 SKIP: $Reason"
    $global:LASTEXITCODE = 0
}

function Read-CombinedLog([string]$Stdout, [string]$Stderr) {
    $parts = @()
    if (Test-Path -LiteralPath $Stdout) { $parts += Get-Content -LiteralPath $Stdout -Raw }
    if (Test-Path -LiteralPath $Stderr) { $parts += Get-Content -LiteralPath $Stderr -Raw }
    return ($parts -join "`n")
}

if (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll")) {
    Write-Skip 'NVIDIA CUDA driver runtime (nvcuda.dll) was not detected'
    return
}
if (-not (Test-Path -LiteralPath $ffmpegSource -PathType Leaf)) {
    throw "FFmpeg executable is missing: $ffmpegSource"
}
if (-not (Test-Path -LiteralPath $InputPath -PathType Leaf)) {
    throw "Required fault-injection input is missing: $InputPath"
}
if (-not (Test-Path -LiteralPath $FaultDllPath -PathType Leaf)) {
    throw "Fault-injection DLL is missing; build it with agent\build_fault_injection.ps1: $FaultDllPath"
}

$asciiDll = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($FaultDllPath))
if ($asciiDll.IndexOf('NVJ2K_FI', [StringComparison]::Ordinal) -lt 0) {
    throw "The selected DLL has no NVJ2K_FI marker: $FaultDllPath"
}
if (-not (Test-Path -LiteralPath (Join-Path $runtimeSource 'nvjpeg2k_0.dll') -PathType Leaf)) {
    Write-Skip 'nvjpeg2k_0.dll is not installed beside the FFmpeg runtime'
    return
}

New-Item -ItemType Directory -Path $resultDir -Force | Out-Null
New-Item -ItemType Directory -Path $stage -Force | Out-Null
Copy-Item -LiteralPath (Get-ChildItem -LiteralPath $runtimeSource -Filter '*.dll' -File).FullName -Destination $stage -Force
Copy-Item -LiteralPath $ffmpegSource -Destination (Join-Path $stage 'ffmpeg.exe') -Force
Copy-Item -LiteralPath $FaultDllPath -Destination (Join-Path $stage 'avcodec-63.dll') -Force
$env:PATH = "$stage;$runtimeBin;$runtimeSource;$oldPath"

$cases = @(
    [pscustomobject]@{ Id = 'R5'; Name = 'hwbuf_alloc'; Fault = 'hwbuf_alloc:0:5' },
    [pscustomobject]@{ Id = 'R4'; Name = 'decode_status_9'; Fault = 'decode_status:2:1:9' },
    [pscustomobject]@{ Id = 'R11'; Name = 'decode_allocator_failure'; Fault = 'decode_status:2:1:5' },
    [pscustomobject]@{ Id = 'R12'; Name = 'allocator_free_failure'; Fault = 'free_status:0:100:1' },
    [pscustomobject]@{ Id = 'R14'; Name = 'owned_free_failure'; Fault = 'owned_free_status:0:100:1' },
    [pscustomobject]@{ Id = 'R10'; Name = 'parse_status_10'; Fault = 'parse_status:2:1:10' },
    [pscustomobject]@{ Id = 'R10'; Name = 'decode_status_10'; Fault = 'decode_status:2:1:10' },
    [pscustomobject]@{ Id = 'R10'; Name = 'parse_status_unknown'; Fault = 'parse_status:2:1:11' },
    [pscustomobject]@{ Id = 'R10'; Name = 'decode_status_unknown'; Fault = 'decode_status:2:1:11' },
    [pscustomobject]@{ Id = 'R9'; Name = 'cuda_enter_close'; Fault = 'cuda_enter_close:0:1' }
)

try {
    Write-Output "T61: staging FFmpeg and FI avcodec DLL at $stage"
    Write-Output "T61 input: $InputPath; requested frames: $Frames"
    foreach ($case in $cases) {
        $stdout = Join-Path $resultDir "$($case.Name).stdout.log"
        $stderr = Join-Path $resultDir "$($case.Name).stderr.log"
        $frameHash = Join-Path $resultDir "$($case.Name).framemd5"
        $env:NVJ2K_FI = $case.Fault
        $arguments = @(
            '-nostdin', '-hide_banner', '-loglevel', 'debug', '-threads', '1',
            '-c:v', 'jpeg2000_nvjpeg', '-hwaccel', 'cuda',
            '-i', ('"' + $InputPath + '"'), '-frames:v', "$Frames",
            '-f', 'framemd5', '-y', ('"' + $frameHash + '"')
        )
        $process = Start-HiddenTestProcess -FilePath (Join-Path $stage 'ffmpeg.exe') `
            -WorkingDirectory $stage -Arguments $arguments -Stdout $stdout -Stderr $stderr
        $exitCode = Wait-TestExit $process 120
        $logText = Read-CombinedLog $stdout $stderr
        $frameCount = if (Test-Path -LiteralPath $frameHash) {
            @(Select-String -Path $frameHash -Pattern '^0,').Count
        } else { 0 }
        $reason = ''
        $ok = $exitCode -eq 0 -and $frameCount -eq $Frames -and
            $logText.Contains('NVJ2K_FI: configured')
        $transfer = [regex]::Match($logText,
            'transfer counters: DtoH calls=(\d+) bytes=(\d+), CPU pack calls=(\d+) bytes=(\d+)(?:, pinned planar frames=(\d+))?')
        $dtohCalls = if ($transfer.Success) { [long]$transfer.Groups[1].Value } else { 0L }
        $packCalls = if ($transfer.Success) { [long]$transfer.Groups[3].Value } else { 0L }
        $pinnedPlanarFrames = if ($transfer.Success -and $transfer.Groups[5].Success) {
            [long]$transfer.Groups[5].Value
        } else { 0L }

        switch ($case.Name) {
            'hwbuf_alloc' {
                $injectionCount = [regex]::Matches($logText, 'NVJ2K_FI: hwbuf_alloc frame=').Count
                $allocationWarningCount = [regex]::Matches($logText, 'CUDA frame allocation failed').Count
                $ok = $ok -and $injectionCount -eq 1 -and $allocationWarningCount -eq 1 -and
                    $logText.Contains('using system-memory output') -and $dtohCalls -gt 0 -and
                    ($packCalls -gt 0 -or $pinnedPlanarFrames -gt 0)
                if (-not $ok) { $reason = "expected one allocation failure, system-memory transfers, and $Frames output frames; got injections=$injectionCount warnings=$allocationWarningCount dtoh_calls=$dtohCalls pack_calls=$packCalls pinned_planar_frames=$pinnedPlanarFrames frames=$frameCount exit=$exitCode" }
            }
            'decode_status_9' {
                $marker = $logText.IndexOf('NVJ2K_FI: decode_status frame=2 status=9', [StringComparison]::Ordinal)
                $resumed = $marker -ge 0 -and $logText.Substring($marker).Contains('using CUDA frame planes for')
                $ok = $ok -and $logText.Contains('Decode failed (9)') -and
                    $logText.Contains('using software jpeg2000') -and $resumed
                if (-not $ok) { $reason = "status 9 did not fall back for the affected frame and resume CUDA; frames=$frameCount exit=$exitCode resumed=$resumed" }
            }
            'decode_allocator_failure' {
                $marker = $logText.IndexOf('NVJ2K_FI: decode_status frame=2 status=5', [StringComparison]::Ordinal)
                $resumed = $marker -ge 0 -and $logText.Substring($marker).Contains('using CUDA frame planes for')
                $ok = $ok -and $logText.Contains('Decode failed (5)') -and
                    $logText.Contains('allocator failure during Decode, using software fallback') -and
                    $logText.Contains('using software jpeg2000') -and $resumed
                if (-not $ok) { $reason = "allocator status 5 did not use frame-level software fallback and resume CUDA; frames=$frameCount exit=$exitCode resumed=$resumed" }
            }
            'allocator_free_failure' {
                $freeFailures = [regex]::Matches($logText, 'NVJ2K_FI: free_status (?:device|pinned|decode_state)').Count
                $destroyFailure = $logText.Contains('DecodeStateDestroy failed (5)')
                $cleanupFailure = $logText.Contains('cuMemFree failed') -or
                    $logText.Contains('cuMemFreeHost failed') -or
                    $logText.Contains('failed to release decoder')
                $sourceText = if (Test-Path -LiteralPath $decoderSource) {
                    Get-Content -LiteralPath $decoderSource -Raw
                } else { '' }
                $closeRetRecorded = $sourceText -match '(?s)DecodeStateDestroy failed \(%d\).*?close_ret = close_ret < 0 \? close_ret : AVERROR_EXTERNAL;'
                $ok = $freeFailures -gt 0 -and $exitCode -eq 0 -and $closeRetRecorded -and
                    ($destroyFailure -or $cleanupFailure)
                if (-not $ok) { $reason = "allocator free failure close contract failed; free_failures=$freeFailures destroy_failure=$destroyFailure cleanup_failure=$cleanupFailure close_ret_recorded=$closeRetRecorded frames=$frameCount exit=$exitCode" }
            }
            'owned_free_failure' {
                $freeFailures = [regex]::Matches($logText, 'NVJ2K_FI: owned_free_status (?:device|host)').Count
                $cleanupFailure = $logText.Contains('failed to release decoder-owned CUDA buffers') -or
                    $logText.Contains('failed to release decoder device cache') -or
                    $logText.Contains('failed to release decoder pinned cache')
                $cleanup = [regex]::Match($logText, 'NVJ2K_FI: close_cleanup_complete dev_bufs=(\d+) host_bufs=(\d+) dev_cache=(\d+) pinned_cache=(\d+)')
                $retained = $cleanup.Success -and @($cleanup.Groups | Select-Object -Skip 1 | ForEach-Object { [int]$_.Value } | Where-Object { $_ -gt 0 }).Count -gt 0
                $ok = $ok -and $freeFailures -gt 0 -and $cleanupFailure -and $retained
                if (-not $ok) { $reason = "decoder-owned free failure was not surfaced with retained ownership; free_failures=$freeFailures cleanup_failure=$cleanupFailure retained=$retained frames=$frameCount exit=$exitCode" }
            }
            'parse_status_10' {
                $ok = $ok -and $logText.Contains('StreamParse failed (10)') -and
                    $logText.Contains('using software jpeg2000')
                if (-not $ok) { $reason = "status 10 from StreamParse did not cleanly fall back; frames=$frameCount exit=$exitCode" }
            }
            'decode_status_10' {
                $ok = $ok -and $logText.Contains('Decode failed (10)') -and
                    $logText.Contains('using software jpeg2000')
                if (-not $ok) { $reason = "status 10 from Decode did not cleanly fall back; frames=$frameCount exit=$exitCode" }
            }
            'parse_status_unknown' {
                $marker = $logText.IndexOf('NVJ2K_FI: parse_status frame=2 status=11', [StringComparison]::Ordinal)
                $resumed = $marker -ge 0 -and $logText.Substring($marker).Contains('using CUDA frame planes for')
                $ok = $ok -and $logText.Contains('StreamParse failed (11)') -and
                    $logText.Contains('unknown nvjpeg2k status (11), falling back to software jpeg2000') -and
                    $logText.Contains('using software jpeg2000') -and $resumed
                if (-not $ok) { $reason = "unknown status 11 from StreamParse did not use frame-level software fallback; frames=$frameCount exit=$exitCode resumed=$resumed" }
            }
            'decode_status_unknown' {
                $marker = $logText.IndexOf('NVJ2K_FI: decode_status frame=2 status=11', [StringComparison]::Ordinal)
                $resumed = $marker -ge 0 -and $logText.Substring($marker).Contains('using CUDA frame planes for')
                $ok = $ok -and $logText.Contains('Decode failed (11)') -and
                    $logText.Contains('unknown nvjpeg2k status (11), falling back to software jpeg2000') -and
                    $logText.Contains('using software jpeg2000') -and $resumed
                if (-not $ok) { $reason = "unknown status 11 from Decode did not use frame-level software fallback; frames=$frameCount exit=$exitCode resumed=$resumed" }
            }
            'cuda_enter_close' {
                $cleanup = [regex]::Match($logText, 'NVJ2K_FI: close_cleanup_complete dev_bufs=(\d+) host_bufs=(\d+) dev_cache=(\d+) pinned_cache=(\d+) cuda_stream=(\d+) jpeg_stream=(\d+) decode_state=(\d+) handle=(\d+)')
                $countersClear = $cleanup.Success -and @($cleanup.Groups | Select-Object -Skip 1 | ForEach-Object { [int]$_.Value } | Where-Object { $_ -ne 0 }).Count -eq 0
                $destroyFailed = $logText -match '(?:StreamDestroy|DecodeStateDestroy|nvjpeg2kDestroy) failed'
                $ok = $ok -and $logText.Contains('first CUDA context entry failed during close; retrying resource destruction') -and
                    $countersClear -and -not $destroyFailed
                if (-not $ok) { $reason = "close retry or cleanup counters failed; frames=$frameCount exit=$exitCode countersClear=$countersClear destroyFailed=$destroyFailed" }
            }
        }

        $caseResults.Add([pscustomobject]@{
            id = $case.Id
            scenario = $case.Name
            fault = $case.Fault
            exit_code = $exitCode
            frames_output = $frameCount
            expected_frames = $Frames
            passed = [bool]$ok
            reason = $reason
            stdout = $stdout
            stderr = $stderr
            framemd5 = $frameHash
            dtoh_calls = if ($case.Name -eq 'hwbuf_alloc') { $dtohCalls } else { $null }
            pack_calls = if ($case.Name -eq 'hwbuf_alloc') { $packCalls } else { $null }
        })
        if ($ok) {
            Write-Output "T61 PASS: $($case.Id) $($case.Name), $frameCount/$Frames frames, exit=$exitCode"
        } else {
            $failed++
            Write-Output "T61 FAIL: $($case.Id) $($case.Name): $reason"
        }
    }

    $compileStdout = Join-Path $resultDir 'flush_recovery.compile.stdout.log'
    $compileStderr = Join-Path $resultDir 'flush_recovery.compile.stderr.log'
    $helperExe = Join-Path $stage 'test_t61_flush_recovery.exe'
    $msysHelperExe = "/r/tmp/$([IO.Path]::GetFileName($stage))/test_t61_flush_recovery.exe"
    $compileCommand = "gcc -O2 -I/r/install/include /r/tests/t61_flush_recovery_helper.c -L/r/install/lib -lavformat -lavcodec -lavutil -o $msysHelperExe"
    $compileArguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
        ('"' + (Join-Path $PSScriptRoot '..\agent\msys.ps1') + '"'), ('"' + $compileCommand + '"'))
    $compiler = Start-HiddenTestProcess -FilePath (Get-Command 'powershell.exe').Source `
        -WorkingDirectory 'R:\' -Arguments $compileArguments `
        -Stdout $compileStdout -Stderr $compileStderr
    $compileExit = Wait-TestExit $compiler 120
    if ($compileExit -ne 0 -or -not (Test-Path -LiteralPath $helperExe -PathType Leaf)) {
        throw "T61 flush recovery helper compilation failed with exit code $compileExit."
    }
    $env:NVJ2K_FI = 'hwbuf_alloc:0:5'
    $flushStdout = Join-Path $resultDir 'flush_recovery.stdout.log'
    $flushStderr = Join-Path $resultDir 'flush_recovery.stderr.log'
    $flushProcess = Start-HiddenTestProcess -FilePath $helperExe -WorkingDirectory $stage `
        -Arguments @(('"' + $InputPath + '"'), "$Frames") -Stdout $flushStdout -Stderr $flushStderr
    $flushExit = Wait-TestExit $flushProcess 120
    $flushLog = Read-CombinedLog $flushStdout $flushStderr
    $flushPassed = $flushExit -eq 0 -and $flushLog.Contains('five allocation faults fell back to system memory; decoder flush restored CUDA output')
    $caseResults.Add([pscustomobject]@{
        id = 'R5'; scenario = 'flush_recovery'; fault = 'hwbuf_alloc:0:5'
        exit_code = $flushExit; frames_output = [regex]::Matches($flushLog, 'T61-R5 frame=').Count
        expected_frames = $Frames; passed = [bool]$flushPassed
        reason = if ($flushPassed) { '' } else { 'system-memory fallback or CUDA recovery after flush failed' }
        stdout = $flushStdout; stderr = $flushStderr; framemd5 = $null
    })
    if ($flushPassed) {
        Write-Output 'T61 PASS: R5 flush_recovery, five fallback frames then CUDA restored'
    } else {
        $failed++
        Write-Output 'T61 FAIL: R5 flush_recovery: system-memory fallback or CUDA recovery after flush failed'
        $flushLog | Write-Output
    }

    [Environment]::SetEnvironmentVariable('NVJ2K_FI', $null, 'Process')
    $cudaStdout = Join-Path $resultDir 'cuda_baseline.stdout.log'
    $cudaStderr = Join-Path $resultDir 'cuda_baseline.stderr.log'
    $cudaHash = Join-Path $resultDir 'cuda_baseline.framemd5'
    $cudaArguments = @(
        '-nostdin', '-hide_banner', '-loglevel', 'debug', '-threads', '1',
        '-c:v', 'jpeg2000_nvjpeg', '-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda',
        '-i', ('"' + $InputPath + '"'), '-frames:v', "$Frames",
        '-vf', 'hwdownload,format=gbrp12le', '-f', 'framemd5', '-y', ('"' + $cudaHash + '"')
    )
    $cudaProcess = Start-HiddenTestProcess -FilePath (Join-Path $stage 'ffmpeg.exe') `
        -WorkingDirectory $stage -Arguments $cudaArguments -Stdout $cudaStdout -Stderr $cudaStderr
    $cudaExit = Wait-TestExit $cudaProcess 180
    $cudaLog = Read-CombinedLog $cudaStdout $cudaStderr
    $cudaFrameCount = if (Test-Path -LiteralPath $cudaHash) {
        @(Select-String -Path $cudaHash -Pattern '^0,').Count
    } else { 0 }
    $probeEnd = $cudaLog.IndexOf('After avformat_find_stream_info()', [StringComparison]::Ordinal)
    $outputDecodeLog = if ($probeEnd -ge 0) { $cudaLog.Substring($probeEnd) } else { '' }
    $cudaCountersZero = $probeEnd -ge 0 -and $outputDecodeLog -notmatch 'transfer counters: DtoH calls='
    $probeTransfer = [regex]::Match($cudaLog,
        'transfer counters: DtoH calls=(\d+) bytes=(\d+), CPU pack calls=(\d+) bytes=(\d+)')
    $cudaPassed = $cudaExit -eq 0 -and $cudaFrameCount -eq $Frames -and
        $outputDecodeLog.Contains('using CUDA frame planes for') -and $cudaCountersZero
    $caseResults.Add([pscustomobject]@{
        id = 'R5'; scenario = 'cuda_baseline'; fault = ''
        exit_code = $cudaExit; frames_output = $cudaFrameCount; expected_frames = $Frames
        passed = [bool]$cudaPassed
        reason = if ($cudaPassed) { '' } else { "CUDA baseline failed; frames=$cudaFrameCount/$Frames exit=$cudaExit counters_zero=$cudaCountersZero" }
        stdout = $cudaStdout; stderr = $cudaStderr; framemd5 = $cudaHash
        dtoh_calls = if ($cudaCountersZero) { 0 } else { $null }
        pack_calls = if ($cudaCountersZero) { 0 } else { $null }
        probe_dtoh_calls = if ($probeTransfer.Success) { [long]$probeTransfer.Groups[1].Value } else { 0 }
        probe_pack_calls = if ($probeTransfer.Success) { [long]$probeTransfer.Groups[3].Value } else { 0 }
    })
    if ($cudaPassed) {
        Write-Output "T61 PASS: R5 cuda_baseline, $cudaFrameCount/$Frames CUDA frames, decoder transfer counters=0"
    } else {
        $failed++
        Write-Output "T61 FAIL: R5 cuda_baseline: $($caseResults[-1].reason)"
    }
} finally {
    [Environment]::SetEnvironmentVariable('NVJ2K_FI', $oldFault, 'Process')
    $env:PATH = $oldPath
    $resolvedStage = (Resolve-Path -LiteralPath $stage -ErrorAction SilentlyContinue)
    if ($resolvedStage -and $resolvedStage.ProviderPath.StartsWith('R:\tmp\', [StringComparison]::OrdinalIgnoreCase)) {
        Remove-Item -LiteralPath $resolvedStage.ProviderPath -Recurse -Force -ErrorAction SilentlyContinue
    }
}

$report = [pscustomobject]@{
    schema = 1
    test = 'T61'
    generated_utc = [DateTime]::UtcNow.ToString('o')
    input = (Resolve-Path -LiteralPath $InputPath).Path
    input_sha256 = (Get-FileHash -LiteralPath $InputPath -Algorithm SHA256).Hash.ToLowerInvariant()
    fi_dll = (Resolve-Path -LiteralPath $FaultDllPath).Path
    fi_dll_sha256 = (Get-FileHash -LiteralPath $FaultDllPath -Algorithm SHA256).Hash.ToLowerInvariant()
    frames_requested = $Frames
    result = if ($failed -eq 0) { 'PASS' } else { 'FAIL' }
    cases = @($caseResults)
}
$jsonPath = Join-Path $resultDir 'report.json'
$mdPath = Join-Path $resultDir 'report.md'
$report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $jsonPath -Encoding utf8
$md = @(
    '# T61 Fault Injection Results',
    '',
    "Generated (UTC): $($report.generated_utc)",
    "Input: ``$InputPath`` ($($report.input_sha256))",
    "FI DLL: ``$FaultDllPath`` ($($report.fi_dll_sha256))",
    '',
    '| Item | Scenario | Frames | Exit | Result | Evidence |',
    '|---|---|---:|---:|---|---|'
)
foreach ($caseResult in $caseResults) {
    $state = if ($caseResult.passed) { 'PASS' } else { 'FAIL' }
    $md += "| $($caseResult.id) | $($caseResult.scenario) | $($caseResult.frames_output)/$($caseResult.expected_frames) | $($caseResult.exit_code) | $state | ``$([IO.Path]::GetFileName($caseResult.stderr))`` |"
}
$md += ''
$md += "Overall: **$($report.result)**"
$md -join "`n" | Set-Content -LiteralPath $mdPath -Encoding utf8
Write-Output "T61 report: $mdPath"
Write-Output "T61 JSON: $jsonPath"
$global:LASTEXITCODE = [int]($failed -gt 0)
return
