$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot 'env.ps1')

Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host "         NVJPEG2000 Sample Media Verification Suite       " -ForegroundColor Cyan
Write-Host "==========================================================" -ForegroundColor Cyan

$FFMPEG = "R:\install\bin\ffmpeg.exe"
$env:PATH = "R:\MPV PLAYER AC-4;R:\msys64\ucrt64\bin;" + $env:PATH

$samples = @(Get-ChildItem "R:\samples\jpeg2000" -File | Sort-Object Name)
if (-not (Test-Path -LiteralPath $FFMPEG) -or $samples.Count -eq 0) {
    throw 'FFmpeg or the JPEG 2000 sample corpus is unavailable.'
}
$ErrorActionPreference = "Continue"
$passed = 0
$fallback_pass = 0
$failed = 0

foreach ($sample in $samples) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    # Decode sample using nvjpeg decoder to null sink
    $output = & $FFMPEG -nostdin -nostats -v error -c:v jpeg2000_nvjpeg -i $sample.FullName -map '0:v:0' -progress pipe:1 -f null - 2>&1
    $exitCode = $LASTEXITCODE
    $progress = @($output | Where-Object { $_ -is [string] -and $_ -match '^[A-Za-z0-9_]+=' })
    $output = @($output | Where-Object { $_ -isnot [string] -or $_ -notmatch '^[A-Za-z0-9_]+=' })
    $decoded = ($progress -contains 'progress=end') -and
               [bool]($progress -match '^frame=[1-9]\d*$')
    $sw.Stop()
    $elapsed = [math]::Round($sw.Elapsed.TotalSeconds, 2)
    
    # Check if output is exclusively the known upstream CPU fallback warning for unsupported NLT 0xFF54
    $is_expected_fallback = $false
    if ($exitCode -eq 0 -and $decoded -and $output) {
        $non_nlt_lines = $output | Where-Object { $_ -notmatch "unsupported marker 0xFF54" }
        if (-not $non_nlt_lines) {
            $is_expected_fallback = $true
        }
    }
    
    if ($exitCode -eq 0 -and $decoded -and (-not $output)) {
        Write-Host "  [PASS] $($sample.Name) (${elapsed}s)" -ForegroundColor Green
        $passed++
    } elseif ($is_expected_fallback) {
        Write-Host "  [PASS (NLT warning)] $($sample.Name) (${elapsed}s)" -ForegroundColor Green
        $fallback_pass++
    } else {
        Write-Host "  [FAIL] $($sample.Name) (${elapsed}s)" -ForegroundColor Red
        if ($output) {
            $output | Select-Object -First 3 | ForEach-Object { Write-Host "     $_" -ForegroundColor DarkGray }
        }
        $failed++
    }
}

Write-Host "==========================================================" -ForegroundColor Cyan
$total_ok = $passed + $fallback_pass
Write-Host "Sample verification: $total_ok PASSED ($passed without errors, $fallback_pass with expected NLT warnings), $failed FAILED out of $($samples.Count)." -ForegroundColor Cyan
Write-Host "==========================================================" -ForegroundColor Cyan
exit ([int]($failed -ne 0))
