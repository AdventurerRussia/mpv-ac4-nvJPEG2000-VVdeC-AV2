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

# The control establishes that the same production decoder and fixture can
# match the native decoder on both output paths before testing the default.
$powershell = (Get-Command powershell.exe -ErrorAction Stop).Source
& $powershell -NoProfile -ExecutionPolicy Bypass -File $compare -InputPath $fixture `
    -Frames 1 -Jp2YuvHint rgb -Report (Join-Path $ReportRoot 'control-rgb')
$controlExit = $LASTEXITCODE
if ($controlExit -ne 0) {
    Write-Host "T62 ERROR: RGB control failed (exit $controlExit); see $ReportRoot"
    exit 1
}

& $powershell -NoProfile -ExecutionPolicy Bypass -File $compare -InputPath $fixture `
    -Frames 1 -Jp2YuvHint auto -Report (Join-Path $ReportRoot 'default-auto')
$autoExit = $LASTEXITCODE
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
