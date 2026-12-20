param(
    [string]$OutputRoot = 'R:\samples\jpeg2000\generated'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'env.ps1')
$python = 'R:\msys64\ucrt64\bin\python.exe'
$opj = 'R:\msys64\ucrt64\bin\opj_compress.exe'
$ffmpeg = 'R:\install\bin\ffmpeg.exe'
$ffprobe = 'R:\install\bin\ffprobe.exe'
$j2kTools = Join-Path $PSScriptRoot 'j2k_tools.py'
$work = Join-Path 'R:\tmp' ("make-test-streams-{0}" -f [guid]::NewGuid().ToString('N'))
$utf8NoBom = [System.Text.UTF8Encoding]::new($false)

foreach ($required in @($python, $opj, $ffmpeg, $ffprobe, $j2kTools)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required fixture-generation tool is missing: $required"
    }
}
New-Item -ItemType Directory -Path $OutputRoot -Force | Out-Null
New-Item -ItemType Directory -Path $work -Force | Out-Null

function Invoke-Checked {
    param([string]$Path, [string[]]$Arguments, [string]$Purpose)
    & $Path @Arguments | Out-Host
    $code = $LASTEXITCODE
    if ($code -ne 0) {
        throw "$Purpose failed with exit code $code."
    }
}

function Invoke-EncodeRaw {
    param(
        [string]$Name,
        [string]$Filter,
        [string]$PixelFormat,
        [string]$RawExtension,
        [string]$FormatSpec,
        [string[]]$Extra = @()
    )
    $rawPath = Join-Path $work "$Name.$RawExtension"
    $j2kPath = Join-Path $work "$Name.j2k"
    Invoke-Checked $ffmpeg @('-y', '-hide_banner', '-v', 'error', '-f', 'lavfi', '-i', $Filter,
        '-frames:v', '1', '-pix_fmt', $PixelFormat, '-f', 'rawvideo', $rawPath) "Generate $Name raw pixels"
    Invoke-Checked $opj (@('-i', $rawPath, '-o', $j2kPath, '-F', $FormatSpec, '-mct', '0',
        '-threads', '1') + $Extra) "Encode $Name JPEG 2000"
    return $j2kPath
}

function New-MatroskaFixture {
    param(
        [string]$InputPath,
        [string]$Name,
        [switch]$Bt709
    )
    $outputPath = Join-Path $OutputRoot $Name
    $arguments = @('-y', '-hide_banner', '-v', 'error', '-fflags', '+bitexact', '-i', $InputPath,
        '-fflags', '+bitexact', '-map', '0:v:0', '-c:v', 'copy', '-frames:v', '1', '-an',
        '-map_metadata', '-1', '-flags:v', '+bitexact', '-metadata', 'creation_time=2000-01-01T00:00:00Z',
        '-write_crc32', '0')
    if ($Bt709) {
        $arguments += @('-color_range', 'pc', '-colorspace', 'bt709', '-color_primaries', 'bt709', '-color_trc', 'bt709')
    }
    $arguments += @('-f', 'matroska', $outputPath)
    Invoke-Checked $ffmpeg $arguments "Mux $Name"
    return $outputPath
}

function Get-FixtureMetadata {
    param([string]$Name, [string]$Description, [string]$Parameters)
    $path = Join-Path $OutputRoot $Name
    [PSCustomObject][ordered]@{
        name = $Name
        description = $Description
        parameters = $Parameters
        bytes = (Get-Item -LiteralPath $path).Length
        sha256 = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
    }
}

try {
    Write-Host '=== Generating deterministic JPEG 2000 audit fixtures ===' -ForegroundColor Cyan
    $width = 320
    $height = 180
    $rgbJ2k = Invoke-EncodeRaw 'rgb_mct0' "testsrc=size=${width}x${height}:rate=1,format=rgb24" `
        'rgb24' 'raw' "$width,$height,3,8,u"
    $yuvJ2k = Invoke-EncodeRaw 'ycbcr_mct0' "testsrc=size=${width}x${height}:rate=1,format=yuv444p" `
        'yuv444p' 'yuv' "$width,$height,3,8,u@1x1:1x1:1x1"

    $rgbUntagged = New-MatroskaFixture $rgbJ2k 'rgb_mct0_untagged.mkv'
    $rgbTagged = New-MatroskaFixture $rgbJ2k 'rgb_mct0_bt709.mkv' -Bt709
    $yuvTagged = New-MatroskaFixture $yuvJ2k 'ycbcr_mct0_bt709.mkv' -Bt709
    $yuvUntagged = New-MatroskaFixture $yuvJ2k 'ycbcr_mct0_untagged.mkv'

    $corruptJ2k = Join-Path $work 'corrupt_middle.j2k'
    Invoke-Checked $python @($j2kTools, 'corrupt', $rgbJ2k, $corruptJ2k,
        '--mode', 'flip', '--seed', '45917', '--at-byte', '384') 'Create deterministic corrupt frame'
    $valid = [IO.File]::ReadAllBytes($rgbJ2k)
    $bad = [IO.File]::ReadAllBytes($corruptJ2k)
    $sequenceBytes = [byte[]]::new($valid.Length + $bad.Length + $valid.Length)
    [Array]::Copy($valid, 0, $sequenceBytes, 0, $valid.Length)
    [Array]::Copy($bad, 0, $sequenceBytes, $valid.Length, $bad.Length)
    [Array]::Copy($valid, 0, $sequenceBytes, $valid.Length + $bad.Length, $valid.Length)
    $sequencePath = Join-Path $work 'corrupt_sequence.j2k'
    [IO.File]::WriteAllBytes($sequencePath, $sequenceBytes)
    $corruptMkv = Join-Path $OutputRoot 'corrupt_one_frame.mkv'
    Invoke-Checked $ffmpeg @('-y', '-hide_banner', '-v', 'error', '-f', 'j2k_pipe', '-framerate', '1',
        '-i', $sequencePath, '-fflags', '+bitexact', '-map', '0:v:0', '-c:v', 'copy', '-fps_mode', 'passthrough',
        '-an', '-map_metadata', '-1', '-metadata', 'creation_time=2000-01-01T00:00:00Z',
        '-write_crc32', '0', '-f', 'matroska', $corruptMkv) 'Mux three-frame corrupt sample'

    $bigWidth = 2048
    $bigHeight = 1080
    $bigJ2kWork = Invoke-EncodeRaw 'big_tile_2048x1080' `
        "color=c=black:s=${bigWidth}x${bigHeight}:r=1,format=gray" 'gray' 'raw' `
        "$bigWidth,$bigHeight,1,8,u" @('-t', "$bigWidth,$bigHeight")
    $bigJ2k = Join-Path $OutputRoot 'big_tile_2048x1080.j2k'
    Copy-Item -LiteralPath $bigJ2kWork -Destination $bigJ2k -Force

    $wrappedPath = Join-Path $work 'enumcs18.jp2'
    Invoke-Checked $python @($j2kTools, 'wrap-jp2', $rgbJ2k, $wrappedPath, '--enumcs', '18') 'Wrap J2K as JP2 EnumCS 18'
    $probe = & $ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,width,height -of json $wrappedPath 2>&1
    if ($LASTEXITCODE -ne 0 -or ($probe -join "`n") -notmatch '"codec_name"\s*:\s*"jpeg2000"') {
        throw "ffprobe did not accept the enumcs 18 wrapper: $($probe -join ' ')"
    }
    Write-Host 'ffprobe accepted the enumcs 18 JP2 wrapper.' -ForegroundColor Green

    $generatedNames = @(
        'rgb_mct0_untagged.mkv', 'rgb_mct0_bt709.mkv',
        'ycbcr_mct0_bt709.mkv', 'ycbcr_mct0_untagged.mkv',
        'corrupt_one_frame.mkv', 'big_tile_2048x1080.j2k'
    )
    $fixtureRecords = [System.Collections.Generic.List[object]]::new()
    foreach ($name in $generatedNames) {
        $description = switch -Exact ($name) {
            'rgb_mct0_untagged.mkv' { 'RGB component data, MCT disabled, no color tags' }
            'rgb_mct0_bt709.mkv' { 'RGB component data, MCT disabled, BT.709 Matroska tags' }
            'ycbcr_mct0_bt709.mkv' { 'Y/Cb/Cr component data, MCT disabled, BT.709 Matroska tags' }
            'ycbcr_mct0_untagged.mkv' { 'Y/Cb/Cr component data, MCT disabled, no color tags' }
            'corrupt_one_frame.mkv' { 'Three codestream frames with the middle frame deterministically damaged' }
            'big_tile_2048x1080.j2k' { '2048x1080 grayscale codestream encoded as one tile' }
        }
        $parameters = if ($name -like 'big_tile*') { 'lossless; tile=2048x1080; threads=1' } else { 'lossless; 320x180; MCT=0; threads=1' }
        $fixtureRecords.Add((Get-FixtureMetadata $name $description $parameters))
    }

    $references = [System.Collections.Generic.List[object]]::new()
    foreach ($pattern in @('sample_colr_*.jp2', 'sample_nlt*.jp2')) {
        foreach ($sample in Get-ChildItem -LiteralPath 'R:\samples\jpeg2000' -Filter $pattern -File | Sort-Object Name) {
            $references.Add([PSCustomObject][ordered]@{
                path = "samples/jpeg2000/$($sample.Name)"
                sha256 = (Get-FileHash -LiteralPath $sample.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
            })
        }
    }
    $manifest = [PSCustomObject][ordered]@{
        schema = 1
        encoder = 'OpenJPEG opj_compress 2.5.4; one thread; lossless 5-3'
        fixtures = @($fixtureRecords)
        existing_reference_samples = @($references)
        jp2_enumcs18_ffprobe_check = 'PASS'
    }
    $manifestJson = $manifest | ConvertTo-Json -Depth 8
    [IO.File]::WriteAllText((Join-Path $OutputRoot 'manifest.json'), ($manifestJson + "`n"), $utf8NoBom)
    Write-Host ("Generated {0} fixtures and {1} existing sample references under {2}" -f $fixtureRecords.Count, $references.Count, $OutputRoot) -ForegroundColor Green
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
