param(
    [string[]]$Items = @(),
    [switch]$All,
    [switch]$List
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'env.ps1')
$root = 'R:\'
$registryPath = Join-Path $root 'tests\audit\findings.json'
$agentRoot = Join-Path $root 'agent'
$runner = Join-Path $agentRoot 'run_all_tests.ps1'
$compare = Join-Path $agentRoot 'j2k_compare.ps1'
$sanitizer = Join-Path $agentRoot 'sanitize.ps1'
$faultBuilder = Join-Path $agentRoot 'build_fault_injection.ps1'
$powerShellExe = (Get-Command 'powershell.exe' -ErrorAction Stop).Source
$registry = Get-Content -LiteralPath $registryPath -Raw | ConvertFrom-Json
$knownIds = @($registry.findings | ForEach-Object { $_.id })

if ($All -and $Items.Count) { throw 'Use -All or -Items, not both.' }
if (-not $List -and -not $All -and -not $Items.Count) { throw 'Select findings with -Items R5,R6 or -All. Use -List to inspect the registry.' }
if ($All -or ($List -and -not $Items.Count)) { $selectedIds = @($knownIds) } else { $selectedIds = @($Items | ForEach-Object { $_.Trim().ToUpperInvariant() } | Where-Object { $_ } | Select-Object -Unique) }
$unknown = @($selectedIds | Where-Object { $knownIds -notcontains $_ })
if ($unknown.Count) { throw "Unknown audit item(s): $($unknown -join ', '). Valid IDs: $($knownIds -join ', ')" }

if ($List) {
    $registry.findings | Select-Object id, severity, verdict, title, evidence | Format-Table -AutoSize
    return
}

$timestamp = [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssZ')
$auditResultRoot = Join-Path $root 'tests\results\audit'
$runDirectory = Join-Path $auditResultRoot $timestamp
New-Item -ItemType Directory -Path $runDirectory -Force | Out-Null
$runRows = [Collections.Generic.List[object]]::new()
$t61Ids = @('R4', 'R5', 'R9', 'R10', 'R12')
$t61Selected = @($selectedIds | Where-Object { $t61Ids -contains $_ }).Count -gt 0
$t61Exit = $null
$t61Report = $null
$t61Log = ''
$t61BuildRequired = $false
$t61BuildExit = $null
$t61BuildLog = $null

function Invoke-ChildPowerShell {
    param([string[]]$Arguments)
    # Child PowerShell and native tools commonly write diagnostics to stderr.
    # Capture those diagnostics without letting the audit's Stop preference
    # terminate the parent before the child has restored its temporary state.
    $auditErrorAction = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        $output = @(& $powerShellExe -NoLogo -NoProfile -ExecutionPolicy Bypass @Arguments 2>&1)
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $auditErrorAction
    }
    [pscustomobject]@{ ExitCode = $code; Output = @($output) }
}

function Invoke-TestSelection {
    param([string]$Selection, [string]$LogPath)
    # Isolate test scripts that use `exit` so they cannot stop this audit process.
    $child = Invoke-ChildPowerShell -Arguments @('-File', $runner, '-Only', $Selection)
    $output = $child.Output
    $code = $child.ExitCode
    $output | ForEach-Object { $_.ToString() } | Set-Content -LiteralPath $LogPath -Encoding utf8
    [pscustomobject]@{ ExitCode = $code; Text = ($output | ForEach-Object { $_.ToString() }) -join "`n"; Log = $LogPath }
}

function Test-RunnerSelectionPassed {
    param([object]$Result, [string]$TestNamePrefix)
    if ($Result.ExitCode -ne 0) { return $false }
    if ($Result.Text -match '(?m)^\s*\[SKIP\]') { return $false }
    $passMarker = '(?m)^\s*\[PASS\]\s+' + [regex]::Escape($TestNamePrefix)
    if ($Result.Text -notmatch $passMarker) { return $false }
    return $Result.Text -match '(?m)^Final summary:\s+\d+ PASSED,\s+0 FAILED,\s+\d+ SKIPPED(?:\s+\([^\r\n]*\))?\.'
}

if ($t61Selected) {
    $t61StartedUtc = [DateTime]::UtcNow
    $t61BuildRequired = Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll"
    if ($t61BuildRequired) {
        $t61BuildLog = Join-Path $runDirectory 'T61-build.log'
        # Native compiler diagnostics arrive on stderr.  With the audit's
        # Stop preference, PowerShell can terminate this process while the
        # nested FI builder is still inside its source-overlay transaction,
        # leaving NVJ2K_FI markers in the production source.  Capture the
        # child output under Continue and restore the strict preference after
        # the child has completed its own finally block.
        $buildChild = Invoke-ChildPowerShell -Arguments @('-File', $faultBuilder, '-Mode', 'Faults')
        $buildOutput = $buildChild.Output
        $t61BuildExit = $buildChild.ExitCode
        $buildOutput | ForEach-Object { $_.ToString() } | Set-Content -LiteralPath $t61BuildLog -Encoding utf8
    }

    if (-not $t61BuildRequired -or ($t61BuildExit -eq 0 -and (Test-Path -LiteralPath (Join-Path $root 'tests\results\fault_injection\bin\avcodec-63.dll') -PathType Leaf))) {
        $t61LogPath = Join-Path $runDirectory 'T61.log'
        $t61Run = Invoke-TestSelection -Selection 'T61' -LogPath $t61LogPath
        $t61Exit = $t61Run.ExitCode
        $t61Log = $t61Run.Text
        $t61Match = [regex]::Match($t61Log, '(?m)^T61 JSON: (.+)$')
        if ($t61Match.Success) { $t61Report = $t61Match.Groups[1].Value.Trim() }
        if (-not $t61Report -or -not (Test-Path -LiteralPath $t61Report -PathType Leaf)) {
            $fiResultRoot = Join-Path $root 'tests\results\fault_injection'
            $recentReports = @(Get-ChildItem -LiteralPath $fiResultRoot -Filter 'report.json' -Recurse -File -ErrorAction SilentlyContinue |
                Where-Object { $_.Directory.Name -like 'T61-*' } |
                Sort-Object LastWriteTimeUtc -Descending)
            foreach ($candidate in $recentReports) {
                try {
                    $candidateJson = Get-Content -LiteralPath $candidate.FullName -Raw | ConvertFrom-Json
                    if ($candidateJson.test -eq 'T61' -and [DateTime]::Parse($candidateJson.generated_utc).ToUniversalTime() -ge $t61StartedUtc.AddSeconds(-2)) {
                        $t61Report = $candidate.FullName
                        break
                    }
                } catch { }
            }
        }
    } else {
        if ($null -eq $t61BuildExit -or $t61BuildExit -eq 0) { $t61BuildExit = 1 }
        $t61Exit = $t61BuildExit
        $t61Log = "Fault-injection DLL build failed or did not produce the expected DLL (exit $t61BuildExit). See $t61BuildLog."
        Write-Output $t61Log
    }
}

foreach ($id in $selectedIds) {
    $finding = $registry.findings | Where-Object id -eq $id | Select-Object -First 1
    $status = 'SKIPPED'
    $reason = ''
    $evidence = $null
    $exitCode = $null
    $outputText = ''

    switch ($id) {
        'R1' {
            $logPath = Join-Path $runDirectory 'R1-T40.log'
            $result = Invoke-TestSelection -Selection 'T40' -LogPath $logPath
            $exitCode = $result.ExitCode; $outputText = $result.Text; $evidence = $logPath
            if (Test-RunnerSelectionPassed -Result $result -TestNamePrefix 'test_t40_') {
                $status = 'NOT REPRODUCED'
            } elseif ($outputText -match '(?m)^\s*\[SKIP\]') {
                $status = 'SKIPPED'; $reason = 'T40 prerequisites were unavailable; see the runner output.'
            } else { $status = 'REAL'; $reason = 'T40 failed or the runner did not report a passing T40 test and clean summary.' }
        }
        'R2' {
            $logPath = Join-Path $runDirectory 'R2-T59.log'
            $result = Invoke-TestSelection -Selection 'T59' -LogPath $logPath
            $exitCode = $result.ExitCode; $outputText = $result.Text; $evidence = $logPath
            if ($outputText -match '(?m)^T59 SKIP:') {
                $status = 'SKIPPED'; $reason = 'T59 could not inspect the SDK header; see the runner output.'
            } elseif (Test-RunnerSelectionPassed -Result $result -TestNamePrefix 'test_t59_') {
                $status = 'NOT REPRODUCED'
            } else { $status = 'REAL'; $reason = 'T59 failed or the runner did not report a passing SDK ABI comparison.' }
        }
        'R3' {
            $logPath = Join-Path $runDirectory 'R3-j2k_compare.log'
            $reportPath = Join-Path $runDirectory 'R3-compare'
            $output = @(& $compare -InputPath (Join-Path $root 'samples\jpeg2000\generated\rgb_mct0_bt709.mkv') `
                -Frames 3 -Paths Sysmem,Cuda -PsnrMin 50 -Jp2YuvHint rgb -Report $reportPath 2>&1)
            $exitCode = $LASTEXITCODE
            $outputText = ($output | ForEach-Object { $_.ToString() }) -join "`n"
            $outputText | Set-Content -LiteralPath $logPath -Encoding utf8
            $evidence = Join-Path $reportPath 'report.md'
            $comparisonJsonPath = Join-Path $reportPath 'report.json'
            $comparisonPassed = $false
            if ($exitCode -eq 0 -and (Test-Path -LiteralPath $comparisonJsonPath -PathType Leaf)) {
                try {
                    $comparisonJson = Get-Content -LiteralPath $comparisonJsonPath -Raw | ConvertFrom-Json
                    $comparisonPassed = @($comparisonJson.results | Where-Object { $_.status -ne 'PASS' }).Count -eq 0 -and
                        @($comparisonJson.results | Where-Object { $_.path -in @('Sysmem', 'Cuda') }).Count -eq 2
                } catch { $comparisonPassed = $false }
            }
            if ($comparisonPassed) {
                $status = 'FIXED'
            } else { $status = 'REAL'; $reason = 'Explicit RGB hint did not match the reference output on both routes.' }
        }
        { $t61Ids -contains $_ } {
            $evidence = if ($t61BuildRequired -and $t61BuildExit -ne 0) { $t61BuildLog } elseif ($t61Report) { $t61Report } else { $t61Run.Log }
            $exitCode = $t61Exit
            $casePattern = switch ($id) {
                'R4' { 'R4 decode_status_9' }
                'R5' { 'R5 hwbuf_alloc' }
                'R9' { 'R9 cuda_enter_close' }
                'R10' { 'R10 (?:parse_status_10|decode_status_10)' }
                'R12' { 'R12 allocator_free_failure' }
            }
            if ($t61BuildRequired -and $t61BuildExit -ne 0) {
                $status = 'NEED-INFO'; $reason = "Could not build the required fault-injection DLL (exit $t61BuildExit)."
            } elseif ($t61Report -and (Test-Path -LiteralPath $t61Report)) {
                $t61Json = Get-Content -LiteralPath $t61Report -Raw | ConvertFrom-Json
                $matchingCases = @($t61Json.cases | Where-Object { $_.id -eq $id })
                if ($id -eq 'R10') { $ok = $matchingCases.Count -ge 2 -and @($matchingCases | Where-Object { -not $_.passed }).Count -eq 0 }
                elseif ($id -eq 'R5') { $ok = $matchingCases.Count -ge 2 -and @($matchingCases | Where-Object { -not $_.passed }).Count -eq 0 }
                elseif ($id -eq 'R12') { $ok = $matchingCases.Count -ge 1 -and @($matchingCases | Where-Object { -not $_.passed }).Count -eq 0 }
                else { $ok = $matchingCases.Count -ge 1 -and @($matchingCases | Where-Object { -not $_.passed }).Count -eq 0 }
                if ($id -eq 'R4') {
                    $mpvReports = @(Get-ChildItem -LiteralPath (Join-Path $root 'tests\results\audit') `
                        -Filter 'report.json' -Recurse -File -ErrorAction SilentlyContinue |
                        Where-Object { $_.Directory.Name -like 'R4-mpv-seek-*' } |
                        Sort-Object LastWriteTimeUtc -Descending)
                    $mpvPassed = $false
                    foreach ($candidate in $mpvReports) {
                        try {
                            $mpvJson = Get-Content -LiteralPath $candidate.FullName -Raw | ConvertFrom-Json
                            if ($mpvJson.result -eq 'PASS' -and $mpvJson.seek_ack -and
                                $mpvJson.fi_marker_found -and $mpvJson.gpu_path_after_fault -and
                                $mpvJson.gpu_path_after_seek -and $mpvJson.decoder_selection_logged -and
                                $mpvJson.transfer_counter_lines -eq 0 -and $mpvJson.mpv_exit_code -eq 0) {
                                $mpvPassed = $true
                                $evidence = @($evidence, $candidate.FullName)
                                break
                            }
                        } catch { }
                    }
                    $ok = $ok -and $mpvPassed
                    if (-not $mpvPassed) { $reason = 'T61 passed, but the isolated mpv FI seek run did not confirm CUDA output after the injected status and backward seek.' }
                }
                if ($ok) { $status = 'FIXED' } else {
                    $status = 'REAL'
                    if (-not $reason) { $reason = "T61 did not pass all $id scenarios matching '$casePattern'." }
                }
                if ($status -eq 'FIXED') { $exitCode = 0 }
            } elseif ($t61Log -match '(?m)^T61 SKIP:') {
                $status = 'SKIPPED'; $reason = ($t61Log | Select-String -Pattern '(?m)^T61 SKIP:' | Select-Object -First 1).Line
            } else {
                $status = 'REAL'; $reason = 'T61 did not complete successfully; see its evidence log.'
            }
        }
        'R6' {
            $inputPath = Join-Path $root 'samples\jpeg2000\test_12bit_1min_144mbps.mkv'
            $threadMatrix = @(
                [pscustomobject]@{ Name = 'sysmem-t1'; Threads = 1; Hw = 'None' },
                [pscustomobject]@{ Name = 'sysmem-t4'; Threads = 4; Hw = 'None' },
                [pscustomobject]@{ Name = 'cuda-t1'; Threads = 1; Hw = 'Cuda' },
                [pscustomobject]@{ Name = 'cuda-t4'; Threads = 4; Hw = 'Cuda' }
            )
            $threadEvidence = [Collections.Generic.List[string]]::new()
            $outputLines = [Collections.Generic.List[string]]::new()
            $matrixPassed = $true
            foreach ($case in $threadMatrix) {
                $threadReport = Join-Path $runDirectory "R6-$($case.Name)"
                $threadLog = Join-Path $runDirectory "R6-$($case.Name).log"
                $threadChild = Invoke-ChildPowerShell -Arguments @(
                    '-File', $sanitizer, '-Mode', 'ThreadIds', '-InputPath', $inputPath,
                    '-Frames', '500', '-Threads', [string]$case.Threads, '-Hw', $case.Hw,
                    '-Report', $threadReport)
                $threadOutput = $threadChild.Output
                $threadExit = $threadChild.ExitCode
                $threadOutput | ForEach-Object { $_.ToString() } | Set-Content -LiteralPath $threadLog -Encoding utf8
                $threadJsonPath = Join-Path $threadReport 'report.json'
                $casePassed = $false
                if ($threadExit -eq 0 -and (Test-Path -LiteralPath $threadJsonPath -PathType Leaf)) {
                    try {
                        $threadJson = Get-Content -LiteralPath $threadJsonPath -Raw | ConvertFrom-Json
                        $result = @($threadJson.results | Select-Object -First 1)
                        $casePassed = $threadJson.frames -eq 500 -and $threadJson.threads -eq $case.Threads -and
                            $threadJson.hardware -eq $case.Hw -and $result.Count -eq 1 -and
                            $result[0].frames_output -eq 500 -and $result[0].allocator_thread_mismatches -eq 0 -and
                            $result[0].result -eq 'PASS'
                    } catch { $casePassed = $false }
                }
                if (Test-Path -LiteralPath $threadJsonPath -PathType Leaf) {
                    $threadEvidence.Add($threadJsonPath)
                } else {
                    $threadEvidence.Add($threadLog)
                }
                $outputLines.Add("$($case.Name): exit=$threadExit; report=$threadJsonPath; passed=$casePassed")
                if (-not $casePassed) { $matrixPassed = $false }
            }

            $sanitizeReport = Join-Path $runDirectory 'R6-compute-sanitizer'
            $sanitizeLog = Join-Path $runDirectory 'R6-compute-sanitizer.log'
            $sanitizeChild = Invoke-ChildPowerShell -Arguments @(
                '-File', $sanitizer, '-Mode', 'Sanitizer', '-Tool', 'All', '-InputPath', $inputPath,
                '-Frames', '120', '-Threads', '1', '-Hw', 'None', '-Report', $sanitizeReport)
            $sanitizeOutput = $sanitizeChild.Output
            $sanitizeExit = $sanitizeChild.ExitCode
            $sanitizeOutput | ForEach-Object { $_.ToString() } | Set-Content -LiteralPath $sanitizeLog -Encoding utf8
            $sanitizeOutput | ForEach-Object { $outputLines.Add($_.ToString()) }
            $threadEvidence.Add($sanitizeLog)
            foreach ($parityPath in @(
                (Join-Path $root 'tests\results\nvjpeg2k_frame_threads\latest.json'),
                (Join-Path $root 'tests\results\nvjpeg2k_frame_concurrency\latest.json')
            )) {
                if (Test-Path -LiteralPath $parityPath -PathType Leaf) { $threadEvidence.Add($parityPath) }
            }
            $evidence = @($threadEvidence.ToArray())
            $outputText = $outputLines -join "`n"
            $exitCode = if (-not $matrixPassed) { 1 } else { $sanitizeExit }
            if (-not $matrixPassed) {
                $status = 'REAL'; $reason = 'One or more 500-frame allocator thread-ID routes failed or reported a mismatch.'
            } elseif ($sanitizeExit -eq 0) {
                $status = 'NOT REPRODUCED'; $reason = 'All four 500-frame thread-ID routes and the Compute Sanitizer run passed.'
                if (Test-Path -LiteralPath (Join-Path $sanitizeReport 'report.md')) {
                    $evidence = @($evidence + (Join-Path $sanitizeReport 'report.md'))
                }
            } elseif ($sanitizeExit -eq 2) {
                $status = 'NEED-INFO'
                $reason = 'All four 500-frame thread-ID routes passed with zero mismatches; Compute Sanitizer is unavailable. The script checked CUDA_PATH, C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\*\bin, and PATH; no compute-sanitizer.exe was found.'
            } else {
                $status = 'NEED-INFO'; $reason = "Compute Sanitizer run did not complete cleanly (exit $sanitizeExit)."
            }
        }
        'R7' {
            $source = Join-Path $root 'src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c'
            $required = @('ctx->sw->flags = avctx->flags;', 'ctx->sw->flags2 = avctx->flags2;',
                'ctx->sw->err_recognition = avctx->err_recognition;', 'ctx->sw->skip_frame = avctx->skip_frame;',
                'ctx->sw->colorspace = avctx->colorspace;', 'ctx->sw->color_range = avctx->color_range;')
            $missing = @($required | Where-Object { -not (Select-String -LiteralPath $source -SimpleMatch $_ -Quiet) })
            $logPath = Join-Path $runDirectory 'R7-source-contract.log'
            if ($missing.Count) {
                $status = 'REAL'; $reason = "Missing sw_fallback settings: $($missing -join ', ')"
                $outputText = $reason
            } else {
                $status = 'FIXED'; $outputText = 'R7 source contract PASS: flags, flags2, err_recognition, skip_frame, and color metadata are copied.'
            }
            $outputText | Set-Content -LiteralPath $logPath -Encoding utf8
            $exitCode = if ($missing.Count) { 1 } else { 0 }; $evidence = $logPath
        }
        'R8' {
            $logPath = Join-Path $runDirectory 'R8-T18.log'
            $result = Invoke-TestSelection -Selection 'T18' -LogPath $logPath
            $exitCode = $result.ExitCode; $outputText = $result.Text; $evidence = $logPath
            if (Test-RunnerSelectionPassed -Result $result -TestNamePrefix 'test_t18_') {
                $status = 'FIXED'
            } elseif ($outputText -match '(?m)^\s*\[SKIP\]') {
                $status = 'SKIPPED'; $reason = 'T18 prerequisites were unavailable; see the runner output.'
            } else { $status = 'REAL'; $reason = 'T18 pool size regression failed or the runner did not report a clean summary.' }
        }
        'N1' {
            $reference = Join-Path $root 'samples\jpeg2000\nlt_non3_reference.jp2'
            if (Test-Path -LiteralPath $reference) {
                $status = 'NEED-INFO'; $reason = 'Reference stream exists, but no trusted expected decoder is registered.'
            } else {
                $status = 'SKIPPED'; $reason = 'No trusted non-type-3 Part-2 reference stream is available.'
            }
        }
    }

    $finding.verdict = $status
    $finding.last_run = [DateTime]::UtcNow.ToString('o')
    $finding.evidence = $evidence
    $runRows.Add([pscustomobject]@{
        id = $id; title = $finding.title; verdict = $status; exit_code = $exitCode
        reason = $reason; evidence = $evidence; output = $outputText
    })
    Write-Output ("{0}: {1}{2}" -f $id, $status, $(if ($reason) { " - $reason" } else { '' }))
}

$registry | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath $registryPath -Encoding utf8
$reportObject = [pscustomobject]@{
    schema = 1; generated_utc = [DateTime]::UtcNow.ToString('o')
    items = @($runRows); registry = $registryPath
}
$jsonReport = Join-Path $auditResultRoot 'latest.json'
$mdReport = Join-Path $auditResultRoot 'latest.md'
$reportObject | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath $jsonReport -Encoding utf8
$lines = @('# JPEG 2000 Audit Results', '', "Generated (UTC): $($reportObject.generated_utc)", '',
    '| Item | Verdict | Exit | Finding | Evidence |', '|---|---|---:|---|---|')
foreach ($row in $runRows) {
    $evidenceText = if ($row.evidence -is [array]) { $row.evidence -join '<br>' } else { [string]$row.evidence }
    $lines += "| $($row.id) | $($row.verdict) | $($row.exit_code) | $($row.title) | $evidenceText |"
}
$lines += ''
$lines -join "`n" | Set-Content -LiteralPath $mdReport -Encoding utf8
Write-Output "Audit report: $mdReport"
Write-Output "Audit JSON: $jsonReport"
