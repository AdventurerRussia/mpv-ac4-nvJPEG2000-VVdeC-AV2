$ErrorActionPreference = 'Stop'
$source = 'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c'
$current = 'R:\tmp\nvj2k-current-for-red.c'
$old = 'R:\tmp\nvj2k-head-red.c'
Copy-Item -LiteralPath $source -Destination $current -Force
git -C src/ffmpeg-upstream show HEAD:libavcodec/nvjpeg2kdec.c | Out-File -LiteralPath $old -Encoding utf8
try {
    Copy-Item -LiteralPath $old -Destination $source -Force
    & powershell -ExecutionPolicy Bypass -File agent/build_fault_injection.ps1 -Mode Faults
    if ($LASTEXITCODE -ne 0) { throw "old FI build failed: $LASTEXITCODE" }
}
finally {
    Copy-Item -LiteralPath $current -Destination $source -Force
    Remove-Item -LiteralPath $current, $old -Force -ErrorAction SilentlyContinue
}
Write-Host 'restored active decoder source'
git -C src/ffmpeg-upstream diff --check
git -C src/ffmpeg-upstream status --short
