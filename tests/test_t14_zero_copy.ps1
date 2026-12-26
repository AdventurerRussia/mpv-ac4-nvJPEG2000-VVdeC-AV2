$ErrorActionPreference = 'Stop'
$ffmpeg = Join-Path $PSScriptRoot '..\install\bin\ffmpeg.exe'
$sample = Join-Path $PSScriptRoot '..\samples\jpeg2000\test_12bit_1min_144mbps.mkv'
$yuvSample = Join-Path $PSScriptRoot '..\samples\jpeg2000\test_yuv420.mkv'
$resChangeSample = Join-Path $PSScriptRoot '..\samples\jpeg2000\seq_res_change.j2k'
$env:PATH = "$(Split-Path $ffmpeg);$PSScriptRoot\..\msys64\ucrt64\bin;" + $env:PATH
$tempDir = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\tmp')).ProviderPath
$compareDir = Join-Path $tempDir ("nvjpeg2k-zero-copy-" + [guid]::NewGuid().ToString('N'))
$log = Join-Path $compareDir 'one-frame.log'
$logMulti = Join-Path $compareDir '24-frames.log'
foreach ($file in @($ffmpeg, $sample, $yuvSample, $resChangeSample)) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing T14 input: $file" }
}
if (-not (Test-Path -LiteralPath "$env:WINDIR\System32\nvcuda.dll")) {
    Write-Output 'T14 SKIP: NVIDIA CUDA driver unavailable'
    exit 0
}
function Assert-ZeroTransfersForHwInstance {
    param([string]$LogText, [string]$Label)
    # PowerShell can wrap native stderr records at the console width while
    # redirecting 2>&1. Collapse that formatting before matching the decoder
    # evidence so a wrapped "FFmpeg" line is still recognized.
    $normalizedLog = $LogText -replace '\s+', ' '
    $hwIds = [regex]::Matches($normalizedLog, '\[jpeg2000_nvjpeg @ (0x?[0-9a-fA-F]+)\] nvjpeg2k: using CUDA context supplied by F\s*Fmpeg hw device') |
             ForEach-Object { $_.Groups[1].Value } | Select-Object -Unique
    if (-not $hwIds) { throw "[$Label] Supplied CUDA context was not used" }
    foreach ($id in $hwIds) {
        if ($normalizedLog -match "\[jpeg2000_nvjpeg @ $([regex]::Escape($id))\] nvjpeg2k: transfer counters:") {
            throw "[$Label] Unexpected DtoH/CPU-pack transfer on CUDA instance $id"
        }
    }
}

try {
    New-Item -ItemType Directory -Path $compareDir -Force | Out-Null
    $sysRaw = Join-Path $compareDir 'system.raw'
    $hwRaw = Join-Path $compareDir 'cuda.raw'

    # 1. Single-frame byte-exact plane parity & zero transfer counters
    $ErrorActionPreference = 'Continue'
    & $ffmpeg -y -hide_banner -loglevel error -c:v jpeg2000_nvjpeg `
        -i $sample -frames:v 1 -an -pix_fmt gbrp12le -f rawvideo $sysRaw 2>&1 | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "System-memory reference decode failed with code $LASTEXITCODE" }

    & $ffmpeg -y -hide_banner -loglevel verbose -nostats `
        -hwaccel cuda -hwaccel_output_format cuda -c:v jpeg2000_nvjpeg `
        -i $sample -frames:v 1 -an -vf 'hwdownload,format=gbrp12le' -f rawvideo $hwRaw 2>&1 |
        Tee-Object -FilePath $log | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "FFmpeg exited with code $LASTEXITCODE" }
    $text = Get-Content -Raw $log
    if ($text -notmatch 'pixfmt:cuda') { throw 'CUDA hardware frame format was not observed' }
    Assert-ZeroTransfersForHwInstance -LogText $text -Label '1-frame'
    if (-not (Test-Path $sysRaw) -or -not (Test-Path $hwRaw)) { throw 'Raw comparison output is missing' }

    $system = [IO.File]::ReadAllBytes($sysRaw)
    $cuda = [IO.File]::ReadAllBytes($hwRaw)
    $planeBytes = 1998 * 1080 * 2
    if ($system.Length -ne 3 * $planeBytes -or $cuda.Length -ne 3 * $planeBytes) {
        throw "Unexpected raw output size: system=$($system.Length), cuda=$($cuda.Length)"
    }

    # JPEG 2000 components are R,G,B, while FFmpeg's GBRP planes are G,B,R.
    # The decoder must write each component to plane_map={2,0,1} in CUDA mode.
    for ($plane = 0; $plane -lt 3; $plane++) {
        $offset = $plane * $planeBytes
        for ($i = 0; $i -lt $planeBytes; $i++) {
            if ($cuda[$offset + $i] -ne $system[$offset + $i]) {
                throw "CUDA plane mapping mismatch: plane=$plane byte=$i"
            }
        }
    }

    # 2. Multi-frame zero-copy pool reuse (24 frames, 0 DtoH/CPU-pack) + 6-frame hash parity
    & $ffmpeg -hide_banner -loglevel verbose -nostats `
        -hwaccel cuda -hwaccel_output_format cuda -c:v jpeg2000_nvjpeg `
        -i $sample -frames:v 24 -an -progress pipe:1 -f null - 2>&1 |
        Tee-Object -FilePath $logMulti | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "24-frame zero-copy decode failed with code $LASTEXITCODE" }
    $multiText = Get-Content -Raw $logMulti
    if ($multiText -notmatch 'pixfmt:cuda') { throw 'CUDA hardware frame format was not observed in 24-frame run' }
    if ($multiText -notmatch '(?m)^frame=24\s*$' -or $multiText -notmatch '(?m)^progress=end\s*$') {
        throw '24-frame run ended early'
    }
    Assert-ZeroTransfersForHwInstance -LogText $multiText -Label '24-frame'

    $sysHashes = (& $ffmpeg -v error -c:v jpeg2000_nvjpeg -i $sample -frames:v 6 -an -pix_fmt gbrp12le -f framehash -hash sha256 - 2>$null | Where-Object { $_ -notmatch '^#' }) -join "`n"
    if ($LASTEXITCODE -ne 0) { throw 'System-memory framehash decode failed' }
    $hwHashes  = (& $ffmpeg -v error -hwaccel cuda -hwaccel_output_format cuda -c:v jpeg2000_nvjpeg -i $sample -frames:v 6 -an -vf 'hwdownload,format=gbrp12le' -f framehash -hash sha256 - 2>$null | Where-Object { $_ -notmatch '^#' }) -join "`n"
    if ($LASTEXITCODE -ne 0) { throw 'CUDA framehash decode failed' }
    if (@($sysHashes -split "`n" | Where-Object { $_ -match '^\s*\d+,' }).Count -ne 6 -or
        @($hwHashes -split "`n" | Where-Object { $_ -match '^\s*\d+,' }).Count -ne 6 -or $sysHashes -ne $hwHashes) {
        throw "Multi-frame CUDA vs system-memory framehash mismatch"
    }

    # 3. The current decoder keeps CUDA output across YUV and size changes.
    $yuv = (& $ffmpeg -v verbose -nostats -hwaccel cuda -hwaccel_output_format cuda -c:v jpeg2000_nvjpeg `
        -i $yuvSample -frames:v 5 -an -progress pipe:1 -f null - 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0 -or $yuv -notmatch '(?m)^frame=5\s*$' -or $yuv -notmatch 'pixfmt:cuda') {
        throw 'YUV test did not produce five CUDA frames'
    }
    Assert-ZeroTransfersForHwInstance $yuv 'YUV'

    $resizes = (& $ffmpeg -v verbose -nostats -hwaccel cuda -hwaccel_output_format cuda -c:v jpeg2000_nvjpeg `
        -i $resChangeSample -map '0:v:0' -an -progress pipe:1 -f null - 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0 -or $resizes -notmatch '(?m)^frame=2\s*$' -or
        $resizes -notmatch 'w:320 h:240 pixfmt:cuda' -or $resizes -notmatch 'w:640 h:360 pixfmt:cuda') {
        throw 'Resolution-change fixture did not yield both expected CUDA dimensions'
    }
    Assert-ZeroTransfersForHwInstance $resizes 'Resolution change'

    Write-Output 'T14 PASS: GBRP12 parity, 24-frame zero-DtoH, YUV and CUDA resolution change'
    exit 0
} finally {
    if (Test-Path -LiteralPath $compareDir -PathType Container) {
        $resolvedDir = (Resolve-Path -LiteralPath $compareDir).ProviderPath
        if ([IO.Path]::GetDirectoryName($resolvedDir) -eq $tempDir) {
            Remove-Item -LiteralPath $resolvedDir -Recurse -Force
        }
    }
}
