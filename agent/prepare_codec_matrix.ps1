param([string]$OutputDirectory = '')

$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
$envScript = Join-Path $PSScriptRoot 'env.ps1'
if (Test-Path -LiteralPath $envScript) {
    . $envScript
}

$installBin = 'R:\install\bin'
if (-not (Test-Path -LiteralPath $installBin)) {
    $installBin = Join-Path $projectRoot 'install\bin'
}
$projectFfmpeg = Join-Path $installBin 'ffmpeg.exe'
$projectFfprobe = Join-Path $installBin 'ffprobe.exe'
$fixtureRoot = if ($OutputDirectory) {
    [IO.Path]::GetFullPath($OutputDirectory)
} else {
    Join-Path $projectRoot 'samples\codec_matrix'
}
$av2Source = Join-Path $projectRoot 'samples\av2\test_av2_10s.ivf'
$duration = 5.0
$frameRate = 30
$frameCount = [int]($duration * $frameRate)

$jpeg2000Fixture = Join-Path $fixtureRoot 'jpeg2000_5s.mkv'
$vvcFixture = Join-Path $fixtureRoot 'vvc_5s.mkv'
$av2Fixture = Join-Path $fixtureRoot 'av2_5s.mkv'
$manifestPath = Join-Path $fixtureRoot 'manifest.json'

function Invoke-External {
    param(
        [string]$FilePath,
        [string[]]$Arguments
    )

    $output = @(& $FilePath @Arguments 2>&1)
    $exitCode = $LASTEXITCODE
    $text = ($output | ForEach-Object { [string]$_ }) -join [Environment]::NewLine
    if ($exitCode -ne 0) {
        throw ("{0} failed with exit code {1}: {2}" -f $FilePath, $exitCode, $text.Trim())
    }
    return $text
}

function Find-VvencFfmpeg {
    $candidates = @(
        'C:\Program Files\FFmpeg\ffmpeg.exe',
        (Get-Command 'ffmpeg.exe' -ErrorAction SilentlyContinue).Source
    ) | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -Unique

    foreach ($candidate in $candidates) {
        $listing = & $candidate -hide_banner -encoders 2>&1 | ForEach-Object { [string]$_ }
        if (($listing -join "`n") -match '(?m)^\s+\S+\s+libvvenc(?:\s|$)') {
            return $candidate
        }
    }
    return $null
}

function Test-FixtureDuration {
    param(
        [string]$Path,
        [string]$ExpectedCodec
    )

    $jsonText = Invoke-External $projectFfprobe @(
        '-v', 'error',
        '-select_streams', 'v:0',
        '-show_entries', 'format=duration:stream=codec_name,width,height',
        '-of', 'json',
        $Path
    )
    $json = $jsonText | ConvertFrom-Json
    $actualDuration = [double]::Parse(
        [string]$json.format.duration,
        [Globalization.CultureInfo]::InvariantCulture
    )
    $actualCodec = [string]$json.streams[0].codec_name
    if ($actualDuration -lt ($duration - 0.05) -or $actualDuration -gt $duration) {
        throw ("{0} has duration {1:F3}s; expected {2:F1}s" -f $Path, $actualDuration, $duration)
    }
    if ($actualCodec -ne $ExpectedCodec) {
        throw ("{0} has codec '{1}'; expected '{2}'" -f $Path, $actualCodec, $ExpectedCodec)
    }

    return [ordered]@{
        codec    = $actualCodec
        file     = [IO.Path]::GetFileName($Path)
        duration = $actualDuration
        width    = [int]$json.streams[0].width
        height   = [int]$json.streams[0].height
        sha256   = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    }
}

if (-not (Test-Path -LiteralPath $projectFfmpeg)) {
    throw "Project FFmpeg is missing: $projectFfmpeg"
}
if (-not (Test-Path -LiteralPath $projectFfprobe)) {
    throw "Project ffprobe is missing: $projectFfprobe"
}
if (-not (Test-Path -LiteralPath $av2Source)) {
    throw "Source AV2 sample is missing: $av2Source"
}

$vvencFfmpeg = Find-VvencFfmpeg
if (-not $vvencFfmpeg) {
    throw 'A standalone FFmpeg with libvvenc is required for one-time VVC fixture preparation. The project FFmpeg intentionally has no VVC encoder.'
}

New-Item -ItemType Directory -Path $fixtureRoot -Force | Out-Null
$env:PATH = "$installBin;R:\msys64\ucrt64\bin;R:\MPV PLAYER AC-4;$env:PATH"

Write-Host '=== Preparing 5-second codec fixtures ===' -ForegroundColor Cyan
Write-Host ("Output: {0}" -f $fixtureRoot)
Write-Host ("VVC encoder source: {0}" -f $vvencFfmpeg)

Invoke-External $projectFfmpeg @(
    '-hide_banner', '-loglevel', 'error', '-y',
    '-f', 'lavfi',
    '-i', "testsrc2=size=320x180:rate=$frameRate",
    '-t', $duration.ToString([Globalization.CultureInfo]::InvariantCulture),
    '-frames:v', [string]$frameCount,
    '-an',
    '-c:v', 'jpeg2000',
    '-pix_fmt', 'yuv420p',
    '-f', 'matroska',
    $jpeg2000Fixture
) | Out-Null

Invoke-External $vvencFfmpeg @(
    '-hide_banner', '-loglevel', 'error', '-y',
    '-f', 'lavfi',
    '-i', "testsrc2=size=320x180:rate=$frameRate",
    '-t', $duration.ToString([Globalization.CultureInfo]::InvariantCulture),
    '-frames:v', [string]$frameCount,
    '-an',
    '-c:v', 'libvvenc',
    '-preset', 'fast',
    '-qp', '32',
    '-pix_fmt', 'yuv420p10le',
    '-f', 'matroska',
    $vvcFixture
) | Out-Null

# There is no AV2 encoder in the project or in the current host toolchain.
# Produce a deterministic 5-second fixture by remuxing the already encoded
# AV2 sample; T30 still exercises the project's AV2 decoder through mpv.
Invoke-External $projectFfmpeg @(
    '-hide_banner', '-loglevel', 'error', '-y',
    '-i', $av2Source,
    '-map', '0:v:0',
    '-an',
    '-t', $duration.ToString([Globalization.CultureInfo]::InvariantCulture),
    '-c:v', 'copy',
    '-f', 'matroska',
    $av2Fixture
) | Out-Null

$manifest = [ordered]@{
    duration_limit_seconds = $duration
    generated_at           = (Get-Date).ToUniversalTime().ToString('o')
    preparation            = 'Run agent/prepare_codec_matrix.ps1; T30 never encodes during the general test.'
    fixtures               = @(
        [ordered]@{
            name    = 'JPEG2000'
            decoder = 'jpeg2000_nvjpeg'
            path    = 'jpeg2000_5s.mkv'
            source  = 'Generated by project FFmpeg jpeg2000 encoder.'
            probe   = (Test-FixtureDuration $jpeg2000Fixture 'jpeg2000')
        },
        [ordered]@{
            name    = 'VVC'
            decoder = 'libvvdec'
            path    = 'vvc_5s.mkv'
            source  = 'Generated once by standalone FFmpeg libvvenc.'
            probe   = (Test-FixtureDuration $vvcFixture 'vvc')
        },
        [ordered]@{
            name    = 'AV2'
            decoder = 'libdav2d'
            path    = 'av2_5s.mkv'
            source  = 'Remuxed to 5 seconds from the pre-encoded AV2 IVF sample.'
            probe   = (Test-FixtureDuration $av2Fixture 'av2')
        }
    )
}

$manifest | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $manifestPath -Encoding UTF8
Write-Host ("Prepared {0} fixture(s) and manifest: {1}" -f $manifest.fixtures.Count, $manifestPath) -ForegroundColor Green
