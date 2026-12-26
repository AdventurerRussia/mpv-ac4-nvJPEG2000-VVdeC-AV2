$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$ffmpeg = Join-Path $root 'install\bin\ffmpeg.exe'
$sample = Join-Path $root 'samples\jpeg2000\test_4k_30s.mkv'
$resultDir = Join-Path $root 'tests\results\jpeg2000_4k_diagnosis'
foreach ($path in @($ffmpeg, $sample)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing required file: $path" }
}
if (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll")) {
    Write-Output 'T47 SKIP: NVIDIA CUDA driver unavailable'
    exit 0
}
New-Item -ItemType Directory -Path $resultDir -Force | Out-Null
$log = Join-Path $resultDir 't47-gbrp-zero-copy.log'
$common = @('-hide_banner','-nostats','-c:v','jpeg2000_nvjpeg','-i',$sample,
    '-frames:v','6','-an')
$system = & $ffmpeg -loglevel error @common -pix_fmt gbrp -f framehash -hash sha256 - 2>$null
if ($LASTEXITCODE -ne 0) { throw 'System-memory reference failed' }
$ErrorActionPreference = 'Continue'
$cuda = & $ffmpeg -loglevel verbose -hwaccel cuda -hwaccel_output_format cuda @common `
    -vf 'hwdownload,format=gbrp' -pix_fmt gbrp -f framehash -hash sha256 - 2>$log
$code = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
if ($code -ne 0) { throw "CUDA GBRP decode failed with exit code $code" }
$text = Get-Content -Raw -LiteralPath $log
# PowerShell may wrap redirected native stderr at the console width. Normalize
# whitespace before matching evidence so wrapped words do not hide the CUDA
# context handoff.
$normalizedText = $text -replace '\s+', ' '
if ($normalizedText -notmatch 'pixfmt:cuda') { throw 'CUDA hardware-frame evidence is missing' }
$contexts = [regex]::Matches($normalizedText, '\[jpeg2000_nvjpeg @ ([^\]]+)\] nvjpeg2k: using CUDA context supplied by F\s*Fmpeg hw device')
if (!$contexts.Count) { throw 'CUDA decoder context evidence is missing' }
foreach ($ctx in $contexts) {
    if ($normalizedText.Contains("[jpeg2000_nvjpeg @ $($ctx.Groups[1].Value)] nvjpeg2k: transfer counters:")) {
        throw 'GBRP CUDA path used DtoH/CPU-pack fallback'
    }
}
$systemHashes = @($system | Where-Object { $_ -match '^\s*\d+,' })
$cudaHashes = @($cuda | Where-Object { $_ -match '^\s*\d+,' })
if ($systemHashes.Count -ne 6 -or $cudaHashes.Count -ne 6 -or
    ($systemHashes -join "`n") -ne ($cudaHashes -join "`n")) { throw 'GBRP 4K frame hashes differ' }
$report = [pscustomobject]@{
    test = 'T47 8-bit GBRP CUDA zero-copy'
    frames = 6
    matching_hashes = $true
    transfer_counters = $false
    decoder = 'jpeg2000_nvjpeg'
}
$report | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $resultDir 't47.json') -Encoding UTF8
Write-Output 'T47 PASS: six matching 4K GBRP frame hashes, zero CUDA decoder transfer counters'
