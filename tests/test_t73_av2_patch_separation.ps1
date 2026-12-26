$ErrorActionPreference = 'Stop'

# T73: AV2 demux/timing changes must be published in their own mpv patch.
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$av2 = Join-Path $root 'patches\mpv-0.42.0-av2.patch'
$interop = Join-Path $root 'patches\mpv-0.42.0-cuda-d3d11-interop.patch'
$mirrorAv2 = Join-Path $root 'mpv-ac4-repo\patches\mpv-0.42.0-av2.patch'

function Get-Sha256Hex([string]$LiteralPath) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        return ([BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($LiteralPath))).Replace('-', '')).ToUpperInvariant()
    } finally {
        $sha.Dispose()
    }
}

foreach ($path in @($av2, $interop, $mirrorAv2)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "T73 missing patch: $path"
    }
}

if ((Get-Sha256Hex $av2) -cne (Get-Sha256Hex $mirrorAv2)) {
    throw 'T73 local and mirror AV2 patches differ'
}

$av2Text = Get-Content -Raw -LiteralPath $av2
$av2Headers = @($av2Text -split '\r?\n' | Where-Object { $_ -match '^diff --git ' })
$expectedAv2 = @(
    'diff --git a/demux/demux_mkv.c b/demux/demux_mkv.c',
    'diff --git a/demux/demux_lavf.c b/demux/demux_lavf.c'
)
if ($av2Headers.Count -ne $expectedAv2.Count -or
    (Compare-Object $expectedAv2 $av2Headers)) {
    throw "T73 AV2 patch must contain only demux_mkv.c and demux_lavf.c: $($av2Headers -join '; ')"
}
if ($av2Text -notmatch '\{"V_AV2"\s*,\s*"av2"\}' -or
    $av2Text -notmatch 'codec_id == AV_CODEC_ID_AV2' -or
    $av2Text -notmatch 'r_frame_rate') {
    throw 'T73 AV2 patch is missing Matroska mapping or decoded-rate selection'
}

$interopText = Get-Content -Raw -LiteralPath $interop
$interopHeaders = @($interopText -split '\r?\n' | Where-Object { $_ -match '^diff --git ' })
if ($interopHeaders | Where-Object { $_ -match 'demux/demux_(mkv|lavf)\.c' }) {
    throw 'T73 CUDA-D3D11 patch still contains AV2 demux hunks'
}
if ($interopText -match 'V_AV2|AV_CODEC_ID_AV2|r_frame_rate') {
    throw 'T73 CUDA-D3D11 patch still contains AV2-specific code'
}

Write-Output 'T73 PASS: AV2 Matroska/timing changes are isolated from the CUDA-D3D11 patch'
exit 0
