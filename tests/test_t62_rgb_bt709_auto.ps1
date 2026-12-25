param(
    [string]$ReportRoot = ''
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $projectRoot 'agent\env.ps1')
$root = 'R:\'
$compare = Join-Path $root 'agent\j2k_compare.ps1'
$fixture = Join-Path $root 'samples\jpeg2000\generated\rgb_mct0_bt709.mkv'
if (-not $ReportRoot) {
    $stamp = [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssfffZ')
    $ReportRoot = Join-Path $root "tests\results\j2k_compare\t62-$stamp"
}
foreach ($required in @($compare, $fixture)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        Write-Error "T62 required file missing: $required"
        exit 1
    }
}

# Run the RGB control and default comparison concurrently.
$powershell = (Get-Command powershell.exe -ErrorAction Stop).Source
$controlProc = Start-Process -FilePath $powershell -ArgumentList @(
    '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"' + $compare + '"'),
    '-InputPath', ('"' + $fixture + '"'), '-Frames', '1', '-Jp2YuvHint', 'rgb',
    '-Report', ('"' + (Join-Path $ReportRoot 'control-rgb') + '"')
) -WindowStyle Hidden -PassThru
$autoProc = Start-Process -FilePath $powershell -ArgumentList @(
    '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"' + $compare + '"'),
    '-InputPath', ('"' + $fixture + '"'), '-Frames', '1', '-Jp2YuvHint', 'auto',
    '-Report', ('"' + (Join-Path $ReportRoot 'default-auto') + '"')
) -WindowStyle Hidden -PassThru
$null = $controlProc.Handle
$null = $autoProc.Handle
if (-not $controlProc.WaitForExit(120000)) { $controlProc.Kill(); throw 'T62 control timed out' }
if (-not $autoProc.WaitForExit(120000)) { $autoProc.Kill(); throw 'T62 auto timed out' }
$controlExit = $controlProc.ExitCode
$autoExit = $autoProc.ExitCode
$controlProc.Dispose()
$autoProc.Dispose()
if ($controlExit -ne 0) {
    Write-Host "T62 ERROR: RGB control failed (exit $controlExit); see $ReportRoot"
    exit 1
}
if ($autoExit -ne 0) {
    $reportPath = Join-Path $ReportRoot 'default-auto\report.json'
    if (Test-Path -LiteralPath $reportPath -PathType Leaf) {
        $report = Get-Content -LiteralPath $reportPath -Raw | ConvertFrom-Json
        $mismatches = @($report.results | Where-Object {
            $_.status -eq 'FAIL' -and $_.raw_exit.native -eq 0 -and
            $_.raw_exit.nvjpeg -eq 0 -and $_.compared_samples -gt 0 -and
            $_.comparison_pass -eq $false
        })
        if ($mismatches.Count -gt 0) {
            Write-Host "T62 FAIL: default color interpretation differs from native; see $ReportRoot"
            exit 1
        }
    }
    Write-Host "T62 ERROR: default comparison did not complete successfully (exit $autoExit); see $ReportRoot"
    exit 1
}
Write-Host "T62 PASS: RGB control and default match the native decoder; see $ReportRoot"
exit 0
