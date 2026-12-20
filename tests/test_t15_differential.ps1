$ErrorActionPreference = 'Continue'
. (Join-Path $PSScriptRoot 'test_process.ps1')

$ffmpeg = Join-Path $PSScriptRoot '..\install\bin\ffmpeg.exe'
$opjCompress = Join-Path $PSScriptRoot '..\msys64\ucrt64\bin\opj_compress.exe'
$env:PATH = "$(Split-Path $ffmpeg);$PSScriptRoot\..\msys64\ucrt64\bin;" + $env:PATH

$tempRoot = Join-Path $PSScriptRoot '..\tmp'
New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null
$script:workDir = Join-Path (Resolve-Path -LiteralPath $tempRoot).Path "nvjpeg2k-t15-$PID"
New-Item -ItemType Directory -Path $script:workDir -Force | Out-Null

$passed = 0
$failed = 0

function Test-LosslessParity {
    param(
        [string]$Name,
        [string]$GenFilter,
        [string]$PixFmt,
        [string[]]$ExtraOpjArgs = @()
    )
    $j2kFile = Join-Path $script:workDir "$Name.j2k"
    $tifFile = Join-Path $script:workDir "$Name.tif"

    # Generate deterministic test pattern via ffmpeg -> tif -> opj_compress (5-3 lossless)
    & $ffmpeg -y -v error -f lavfi -i $GenFilter -frames:v 1 -pix_fmt $PixFmt $tifFile
    if ($LASTEXITCODE -ne 0) { throw "Failed to generate $Name.tif" }

    $opjOut = & $opjCompress -i $tifFile -o $j2kFile @ExtraOpjArgs 2>&1
    if ($LASTEXITCODE -ne 0) { throw "opj_compress failed for ${Name}: $opjOut" }

    # Compare jpeg2000_nvjpeg vs native jpeg2000 using PSNR (handles packed vs planar RGB transparently)
    $psnrOut = & $ffmpeg -hide_banner -loglevel info -c:v jpeg2000_nvjpeg -i $j2kFile -c:v jpeg2000 -i $j2kFile -lavfi "[0:v][1:v]psnr" -f null - 2>&1
    $exit = $LASTEXITCODE
    $psnrLine = $psnrOut | Select-String "PSNR" | Select-Object -Last 1

    if ($exit -eq 0 -and $psnrLine -match "average:inf") {
        Write-Host "  [PASS] $Name (exact lossless parity: average:inf)" -ForegroundColor Green
        $script:passed++
    } else {
        Write-Host "  [FAIL] $Name (exit=$exit, $psnrLine)" -ForegroundColor Red
        $script:failed++
    }
}

function Test-SamplePsnr {
    param(
        [string]$SampleName,
        [int]$Frames = 3,
        [double]$MinPsnr = 55.0
    )
    $samplePath = Join-Path $PSScriptRoot "..\samples\jpeg2000\$SampleName"
    if (-not (Test-Path $samplePath)) {
        Write-Host "  [FAIL] $SampleName (required fixture not found)" -ForegroundColor Red
        $script:failed++
        return
    }
    $psnrOut = & $ffmpeg -hide_banner -loglevel info -c:v jpeg2000_nvjpeg -i $samplePath -c:v jpeg2000 -i $samplePath -frames:v $Frames -lavfi "[0:v]setparams=colorspace=unknown:range=unknown[a];[1:v]setparams=colorspace=unknown:range=unknown[b];[a][b]psnr" -f null - 2>&1
    $exit = $LASTEXITCODE
    $psnrLine = ($psnrOut | Select-String "PSNR" | Select-Object -Last 1)
    if ($exit -eq 0 -and $psnrLine -and $psnrLine.ToString() -match "average:(inf|[\d\.]+)") {
        $val = $Matches[1]
        if ($val -eq "inf" -or [double]$val -ge $MinPsnr) {
            Write-Host "  [PASS] $SampleName (PSNR average:$val >= $MinPsnr)" -ForegroundColor Green
            $script:passed++
            return
        }
    }
    Write-Host "  [FAIL] $SampleName (exit=$exit, $psnrLine)" -ForegroundColor Red
    $script:failed++
}

function Test-CorruptResilience {
    param(
        [string]$Name,
        [byte[]]$Bytes
    )
    $badFile = Join-Path $script:workDir "$Name.j2k"
    [IO.File]::WriteAllBytes($badFile, $Bytes)
    $stdout = Join-Path $script:workDir "$Name.out"
    $stderr = Join-Path $script:workDir "$Name.err"
    $arguments = @('-nostdin', '-v', 'error', '-nostats', '-c:v', 'jpeg2000_nvjpeg',
        '-i', ('"' + $badFile + '"'), '-map', '0:v:0', '-progress', 'pipe:1', '-f', 'null', '-')
    $process = Start-HiddenTestProcess -FilePath $ffmpeg -WorkingDirectory $script:workDir -Arguments $arguments -Stdout $stdout -Stderr $stderr
    $code = Wait-TestExit $process 20
    $diagnostics = Get-Content -LiteralPath $stderr -Raw
    $progress = Get-Content -LiteralPath $stdout -Raw
    $cleanRejection = $code -in @(1, 69) -and
        $diagnostics -match '\[dec:jpeg2000_nvjpeg[^\r\n]*(?:Error submitting packet to decoder:|Decoding error:) Invalid data found'
    $decoded = $code -eq 0 -and $progress -match '(?m)^frame=[1-9]\d*\s*$' -and
        $progress -match '(?m)^progress=end\s*$'
    if (-not ($cleanRejection -or $decoded)) {
        Write-Host "  [FAIL] $Name did not decode or reject the packet cleanly (exit=$code)" -ForegroundColor Red
        $diagnostics | Write-Host
        $script:failed++
    } else {
        Write-Host "  [PASS] $Name handled safely without crash (exit=$code)" -ForegroundColor Green
        $script:passed++
    }
}

try {
    Write-Host "==========================================================" -ForegroundColor Cyan
    Write-Host "  T15: Differential, Edge-Case & Resilience Test Suite    " -ForegroundColor Cyan
    Write-Host "==========================================================" -ForegroundColor Cyan

    Write-Host "`n[1] Synthetic Lossless Parity (opj_compress -> nvjpeg vs native jpeg2000):" -ForegroundColor Cyan
    Test-LosslessParity -Name "rgb24_even"      -GenFilter "testsrc2=size=192x108" -PixFmt "rgb24"
    Test-LosslessParity -Name "rgb24_odd"       -GenFilter "testsrc=size=199x101" -PixFmt "rgb24"
    Test-LosslessParity -Name "rgb48_16bit"     -GenFilter "testsrc2=size=128x96"  -PixFmt "rgb48le"
    Test-LosslessParity -Name "gray8_odd"       -GenFilter "testsrc=size=199x101" -PixFmt "gray"
    Test-LosslessParity -Name "gray16_even"     -GenFilter "testsrc2=size=160x120" -PixFmt "gray16le"
    Test-LosslessParity -Name "multitile_64"    -GenFilter "testsrc2=size=192x108" -PixFmt "rgb24" -ExtraOpjArgs @('-t', '64,64')
    Test-LosslessParity -Name "canvas_offset"   -GenFilter "testsrc2=size=192x108" -PixFmt "rgb24" -ExtraOpjArgs @('-d', '17,23')

    Write-Host "`n[2] Sample Media Differential PSNR (nvjpeg vs native jpeg2000):" -ForegroundColor Cyan
    Test-SamplePsnr -SampleName "frame0.j2k"       -Frames 1
    Test-SamplePsnr -SampleName "f_rgb24.j2k"      -Frames 1
    Test-SamplePsnr -SampleName "f_size_rgb24.j2k" -Frames 1
    Test-SamplePsnr -SampleName "f_yuv420.j2k"     -Frames 1
    Test-SamplePsnr -SampleName "f_yuv444.j2k"     -Frames 1
    Test-SamplePsnr -SampleName "test_gray.mkv"    -Frames 3
    Test-SamplePsnr -SampleName "test_12bit.mkv"   -Frames 3
    Test-SamplePsnr -SampleName "test_yuv420.mkv"  -Frames 3
    Test-SamplePsnr -SampleName "test_yuv422.mkv"  -Frames 3
    Test-SamplePsnr -SampleName "test_yuv444.mkv"  -Frames 3

    Write-Host "`n[3] Corrupt / Truncated Bitstream Resilience:" -ForegroundColor Cyan
    $validBytes = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot "..\samples\jpeg2000\f_rgb24.j2k"))
    Test-CorruptResilience -Name "truncated_16b"  -Bytes ($validBytes[0..15])
    Test-CorruptResilience -Name "truncated_half" -Bytes ($validBytes[0..([int]($validBytes.Length / 2))])
    $flipped = [byte[]]$validBytes.Clone()
    for ($i = 40; $i -lt 120 -and $i -lt $flipped.Length; $i += 7) { $flipped[$i] = $flipped[$i] -bxor 0xFF }
    Test-CorruptResilience -Name "corrupt_header_bytes" -Bytes $flipped

    Write-Host "`n==========================================================" -ForegroundColor Cyan
    Write-Host "T15 Summary: $passed PASSED, $failed FAILED" -ForegroundColor $(if ($failed -eq 0) { "Green" } else { "Red" })
    Write-Host "==========================================================" -ForegroundColor Cyan
    if ($failed -gt 0) { exit 1 } else { exit 0 }
} finally {
    Remove-Item -LiteralPath $script:workDir -Recurse -Force -ErrorAction SilentlyContinue
}
