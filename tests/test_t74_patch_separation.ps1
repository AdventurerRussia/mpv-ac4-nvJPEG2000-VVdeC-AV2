$ErrorActionPreference = 'Stop'

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$patchDirs = @(
    (Join-Path $root 'patches'),
    (Join-Path $root 'mpv-ac4-repo\patches')
)
$mirror = Join-Path $root 'mpv-ac4-repo'
$resultDir = Join-Path $root 'tests\results\patch_separation\latest'
New-Item -ItemType Directory -Path $resultDir -Force | Out-Null

function Get-Sha256Hex([string]$LiteralPath) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        return ([BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($LiteralPath))).Replace('-', '')).ToUpperInvariant()
    } finally {
        $sha.Dispose()
    }
}

$expected = [ordered]@{
    'ffmpeg-9.0.2-ac4.patch' = @(
        'libavcodec/Makefile', 'libavcodec/ac4_parser.c', 'libavcodec/ac4dec.c',
        'libavcodec/ac4dec_data.h', 'libavcodec/allcodecs.c', 'libavcodec/kbdwin.h',
        'libavcodec/parsers.c'
    )
    'ffmpeg-9.0.2-nvjpeg2k.patch' = @(
        'libavcodec/Makefile', 'libavcodec/allcodecs.c',
        'libavcodec/nvjpeg2k_loader.h', 'libavcodec/nvjpeg2k_pack.h',
        'libavcodec/nvjpeg2kdec.c', 'libavutil/hwcontext_cuda.c',
        'libavutil/hwcontext_cuda.h'
    )
    'ffmpeg-9.0.2-libvvdec.patch' = @(
        'configure', 'libavcodec/Makefile', 'libavcodec/allcodecs.c',
        'libavcodec/libvvdec.c'
    )
    'ffmpeg-9.0.2-libdav2d.patch' = @(
        'configure', 'libavcodec/Makefile', 'libavcodec/allcodecs.c',
        'libavcodec/av2_parser.c', 'libavcodec/codec_desc.c',
        'libavcodec/codec_id.h', 'libavcodec/libdav2d.c',
        'libavcodec/parsers.c', 'libavformat/demux.c',
        'libavformat/isom_tags.c', 'libavformat/ivfenc.c',
        'libavformat/matroska.c', 'libavformat/movenc.c', 'libavformat/riff.c'
    )
    'mpv-0.42.0-libvvdec-priority.patch' = @('common/codecs.c')
    'mpv-0.42.0-dav1d-priority.patch' = @('common/codecs.c')
    'mpv-0.42.0-nvjpeg2k-zero-copy.patch' = @('video/decode/vd_lavc.c')
    'mpv-0.42.0-nvapi-power-profile.patch' = @(
        'meson.build', 'options/options.c', 'options/options.h',
        'player/main.c', 'player/nvapi_pstate.c', 'player/nvapi_pstate.h',
        'player/video.c'
    )
    'mpv-0.42.0-av2.patch' = @('demux/demux_lavf.c', 'demux/demux_mkv.c')
    'mpv-0.42.0-cuda-d3d11-interop.patch' = @(
        'meson.build', 'video/out/hwdec/hwdec_cuda.c',
        'video/out/hwdec/hwdec_cuda.h', 'video/out/hwdec/hwdec_cuda_d3d11.c',
        'video/out/hwdec/hwdec_cuda_gl.c', 'video/out/hwdec/hwdec_cuda_vk.c'
    )
}

# These markers are forbidden in the added lines of a patch whose scope does
# not own the feature. NVAPI is intentionally part of nvjpeg2kdec's optional
# decoder option and is therefore not forbidden there.
$forbidden = @{
    'ffmpeg-9.0.2-ac4.patch' = '(?i)\bAV2\b|dav2d|nvjpeg|libvvdec|nvapi|d3d11'
    'ffmpeg-9.0.2-nvjpeg2k.patch' = '(?i)\bAV2\b|dav2d|libvvdec'
    'ffmpeg-9.0.2-libvvdec.patch' = '(?i)\bAV2\b|dav2d|nvjpeg|AC-4|nvapi'
    'ffmpeg-9.0.2-libdav2d.patch' = '(?i)JPEG2000_NVJPEG|ff_jpeg2000_nvjpeg|nvjpeg2k'
    'mpv-0.42.0-libvvdec-priority.patch' = '(?i)\bAV2\b|dav1d|nvjpeg|nvapi|d3d11'
    'mpv-0.42.0-dav1d-priority.patch' = '(?i)\bAV2\b|dav2d|libvvdec|\bVVC\b|nvjpeg|nvapi|d3d11'
    'mpv-0.42.0-nvjpeg2k-zero-copy.patch' = '(?i)\bAV2\b|dav2d|nvapi|d3d11|libvvdec'
    'mpv-0.42.0-nvapi-power-profile.patch' = '(?i)\bAV2\b|dav2d|libvvdec|cuda-d3d11'
    'mpv-0.42.0-av2.patch' = '(?i)cuda|d3d11|nvjpeg|nvapi|libvvdec'
    'mpv-0.42.0-cuda-d3d11-interop.patch' = '(?i)\bAV2\b|dav2d|libvvdec|nvapi'
}

$findings = [Collections.Generic.List[string]]::new()
$checked = [Collections.Generic.List[object]]::new()
$allPresent = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)

foreach ($name in $expected.Keys) {
    $files = @($patchDirs | ForEach-Object {
        $candidate = Join-Path $_ $name
        if (Test-Path -LiteralPath $candidate -PathType Leaf) { $candidate }
    })
    if ($files.Count -eq 0) {
        $findings.Add("missing patch: $name")
        continue
    }
    [void]$allPresent.Add($name)
    if ($files.Count -eq 2) {
        $hashes = @($files | ForEach-Object { Get-Sha256Hex $_ })
        if ($hashes[0] -cne $hashes[1]) { $findings.Add("local/mirror copy differs: $name") }
    }

    $path = $files[0]
    $text = [IO.File]::ReadAllText($path)
    $paths = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($line in ($text -split "`r?`n")) {
        if ($line -match '^diff --git a/([^ ]+) b/([^ ]+)$') {
            if ($Matches[1] -cne $Matches[2]) { $findings.Add("rename in patch ${name}: $line") }
            [void]$paths.Add($Matches[1])
        }
    }
    $allowed = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($item in $expected[$name]) { [void]$allowed.Add($item) }
    $missing = @($allowed | Where-Object { -not $paths.Contains($_) })
    $extra = @($paths | Where-Object { -not $allowed.Contains($_) })
    if ($missing.Count -or $extra.Count) {
        $findings.Add("path allowlist mismatch in $name; missing=$($missing -join ','); extra=$($extra -join ',')")
    }

    $added = @($text -split "`r?`n" | Where-Object { $_ -match '^\+(?!\+\+\+)' } | ForEach-Object { $_.Substring(1) })
    if ($forbidden.ContainsKey($name)) {
        $hits = @($added | Where-Object { $_ -match $forbidden[$name] })
        if ($hits.Count) {
            $findings.Add("cross-feature marker in ${name}: $($hits[0].Trim())")
        }
    }
    $checked.Add([pscustomobject]@{ patch = $name; paths = @($paths | Sort-Object); source = $path })
}

$known = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
foreach ($name in $expected.Keys) { [void]$known.Add($name) }
foreach ($dir in $patchDirs) {
    foreach ($file in (Get-ChildItem -LiteralPath $dir -Filter '*.patch' -File)) {
        if (-not $known.Contains($file.Name) -and $dir -eq $patchDirs[0]) {
            $findings.Add("unclassified root patch: $($file.Name)")
        }
    }
}

$status = if ($findings.Count) { 'FAIL' } else { 'PASS' }
$md = @(
    "# T74 patch separation",
    '',
    "Result: **$status**",
    "Checked patches: $($checked.Count)",
    '',
    '## Scope inventory',
    ''
)
foreach ($item in $checked) { $md += "- ``$($item.patch)``: $($item.paths -join ', ')" }
if ($findings.Count) {
    $md += '', '## Findings', ''
    foreach ($finding in $findings) { $md += "- $finding" }
}
[IO.File]::WriteAllText((Join-Path $resultDir 'latest.md'), ($md -join "`n") + "`n")
[IO.File]::WriteAllText((Join-Path $resultDir 'latest.json'), (@{
    status = $status
    checked = @($checked)
    findings = @($findings)
} | ConvertTo-Json -Depth 6))

if ($findings.Count) { throw "T74 FAIL: $($findings -join ' | ')" }
Write-Output "T74 PASS: $($checked.Count) patches have isolated scopes and matching mirror copies"
