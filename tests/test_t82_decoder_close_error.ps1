param(
    [string]$InputPath = 'R:\samples\jpeg2000\test_12bit_1min_144mbps.mkv',
    [ValidateRange(1, 120)] [int]$Frames = 120,
    [string]$FaultDllPath = 'R:\tests\results\fault_injection\bin\avcodec-63.dll'
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test_process.ps1')

$runner = Join-Path $PSScriptRoot 'test_t61_fault_injection.ps1'
$decoderSource = 'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c'
$resultRoot = 'R:\tests\results\jpeg2000_audit'
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$resultDir = Join-Path $resultRoot "T82-$stamp"
$stdout = Join-Path $resultDir 't61.stdout.log'
$stderr = Join-Path $resultDir 't61.stderr.log'

if (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll")) {
    Write-Output 'T82 SKIP: NVIDIA CUDA driver runtime (nvcuda.dll) was not detected'
    return
}
if (-not (Test-Path -LiteralPath $runner -PathType Leaf)) {
    throw "T61 reproducer is missing: $runner"
}
if (-not (Test-Path -LiteralPath $FaultDllPath -PathType Leaf)) {
    throw "Fault-injection DLL is missing; build it with agent\build_fault_injection.ps1: $FaultDllPath"
}
New-Item -ItemType Directory -Path $resultDir -Force | Out-Null

$arguments = @('-NoLogo', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $runner,
    '-InputPath', $InputPath, '-Frames', "$Frames", '-FaultDllPath', $FaultDllPath)
$process = Start-HiddenTestProcess -FilePath (Get-Command 'powershell.exe').Source `
    -WorkingDirectory 'R:\' -Arguments $arguments -Stdout $stdout -Stderr $stderr
$exitCode = Wait-TestExit $process 180
$text = @()
if (Test-Path -LiteralPath $stdout) { $text += Get-Content -LiteralPath $stdout -Raw }
if (Test-Path -LiteralPath $stderr) { $text += Get-Content -LiteralPath $stderr -Raw }
$combined = $text -join "`n"
if ($exitCode -ne 0) {
    throw "T82 child T61 run exited with code $exitCode. See $stdout and $stderr."
}
$match = [regex]::Match($combined, '(?m)^T61 JSON:\s*(.+)$')
if (-not $match.Success) {
    throw "T82 could not locate the T61 JSON report. See $stdout and $stderr."
}
$reportPath = $match.Groups[1].Value.Trim()
if (-not (Test-Path -LiteralPath $reportPath -PathType Leaf)) {
    throw "T82 T61 report is missing: $reportPath"
}
$report = Get-Content -LiteralPath $reportPath -Raw | ConvertFrom-Json
$case = @($report.cases | Where-Object { $_.scenario -eq 'allocator_free_failure' }) | Select-Object -First 1
if (-not $case) {
    throw 'T82 T61 report has no allocator_free_failure case.'
}
$evidence = [string]$case.stderr
$stderrText = if (Test-Path -LiteralPath $evidence) { Get-Content -LiteralPath $evidence -Raw } else { '' }
$sourceText = if (Test-Path -LiteralPath $decoderSource) {
    Get-Content -LiteralPath $decoderSource -Raw
} else { '' }
$closeRetRecorded = $sourceText -match '(?s)DecodeStateDestroy failed \(%d\).*?close_ret = close_ret < 0 \? close_ret : AVERROR_EXTERNAL;'
$destroyFailure = $stderrText.Contains('DecodeStateDestroy failed (5)')
$cleanupFailure = $stderrText.Contains('cuMemFree failed') -or
    $stderrText.Contains('cuMemFreeHost failed') -or
    $stderrText.Contains('failed to release decoder')
$observed = $case.passed -and $case.frames_output -eq $Frames -and $case.exit_code -eq 0 -and
    $stderrText.Contains('NVJ2K_FI: free_status') -and
    ($destroyFailure -or $cleanupFailure) -and $closeRetRecorded

$result = [pscustomobject]@{
    schema = 1
    test = 'T82'
    generated_utc = [DateTime]::UtcNow.ToString('o')
    input = $InputPath
    frames = $Frames
    t61_report = $reportPath
    case = $case
    close_ret_recorded_in_source = [bool]$closeRetRecorded
    destroy_failure_logged = [bool]$destroyFailure
    cleanup_failure_logged = [bool]$cleanupFailure
    observed_fixed_close_error = [bool]$observed
    result = if ($observed) { 'PASS: close failure recorded' } else { 'FAIL: close failure contract not verified' }
}
$jsonPath = Join-Path $resultDir 'report.json'
$mdPath = Join-Path $resultDir 'report.md'
$result | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $jsonPath -Encoding utf8
$md = @(
    '# T82 JPEG2000 decoder close error reproducer',
    '',
    "Input: ``$InputPath``",
    "Frames: $Frames",
    "T61 report: ``$reportPath``",
    '',
    '| Observation | Value |',
    '|---|---|',
    "| Frames output | $($case.frames_output)/$Frames |",
    "| FFmpeg exit code | $($case.exit_code) |",
    "| DecodeStateDestroy failed (5) in log | $destroyFailure |",
    "| CUDA cleanup failure in log | $cleanupFailure |",
    "| close_ret records DecodeStateDestroy failure in source | $closeRetRecorded |",
    "| Verdict | $($result.result) |",
    '',
    'The decoder reports an allocator destruction failure during close and records AVERROR_EXTERNAL in close_ret. FFmpeg still exits successfully because its public context-free path does not propagate decoder close return values.'
)
$md -join "`n" | Set-Content -LiteralPath $mdPath -Encoding utf8
Write-Output "T82 report: $mdPath"
if ($observed) {
    Write-Output 'T82 PASS: allocator cleanup failure is recorded in close_ret; FFmpeg API exit remains 0 because avcodec_free_context ignores close return values.'
    exit 0
} else {
    Write-Output 'T82 FAIL: expected hidden allocator cleanup failure was not reproduced.'
    exit 1
}
