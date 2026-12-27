param(
    [Parameter(Mandatory = $true)] [string]$ZipPath,
    [string]$WorkspaceRoot = ''
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
if (-not $WorkspaceRoot) { $WorkspaceRoot = Split-Path -Parent $PSScriptRoot }

if (-not (Test-Path -LiteralPath $ZipPath -PathType Leaf)) {
    throw "Release ZIP is missing: $ZipPath"
}
if (-not (Test-Path -LiteralPath $WorkspaceRoot -PathType Container)) {
    throw "Release workspace is missing: $WorkspaceRoot"
}

$prefix = 'MPV-AC4-nvJPEG2000-Windows-x64/'
$player = Join-Path $WorkspaceRoot 'MPV PLAYER AC-4'
$ffmpegBin = Join-Path $WorkspaceRoot 'install\bin'
$mpvBuild = Join-Path $WorkspaceRoot 'mpv-build-cuda-short'
$canonical = [ordered]@{
    'mpv.exe'          = (Join-Path $mpvBuild 'mpv.exe')
    'libmpv-2.dll'     = (Join-Path $mpvBuild 'libmpv-2.dll')
    'ffmpeg.exe'       = (Join-Path $ffmpegBin 'ffmpeg.exe')
    'ffprobe.exe'      = (Join-Path $ffmpegBin 'ffprobe.exe')
    'avcodec-63.dll'   = (Join-Path $ffmpegBin 'avcodec-63.dll')
    'avdevice-63.dll'  = (Join-Path $ffmpegBin 'avdevice-63.dll')
    'avfilter-12.dll'  = (Join-Path $ffmpegBin 'avfilter-12.dll')
    'avformat-63.dll'  = (Join-Path $ffmpegBin 'avformat-63.dll')
    'avutil-61.dll'    = (Join-Path $ffmpegBin 'avutil-61.dll')
    'swresample-7.dll' = (Join-Path $ffmpegBin 'swresample-7.dll')
    'swscale-10.dll'   = (Join-Path $ffmpegBin 'swscale-10.dll')
    'libvvdec.dll'     = (Join-Path $ffmpegBin 'libvvdec.dll')
    'nvjpeg2k_0.dll'   = (Join-Path $ffmpegBin 'nvjpeg2k_0.dll')
    'scripts/jpeg2000_autotune.lua' = (Join-Path $WorkspaceRoot 'mpv-ac4-repo\scripts\jpeg2000_autotune.lua')
}

function Get-EntryHash {
    param([System.IO.Compression.ZipArchiveEntry]$Entry)
    $stream = $Entry.Open()
    try {
        $sha = [Security.Cryptography.SHA256]::Create()
        try { return ([BitConverter]::ToString($sha.ComputeHash($stream))).Replace('-', '') }
        finally { $sha.Dispose() }
    } finally { $stream.Dispose() }
}

function Get-PathHash {
    param([string]$Path)
    $stream = [IO.File]::OpenRead($Path)
    try {
        $sha = [Security.Cryptography.SHA256]::Create()
        try { return ([BitConverter]::ToString($sha.ComputeHash($stream))).Replace('-', '') }
        finally { $sha.Dispose() }
    } finally { $stream.Dispose() }
}

$zip = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $ZipPath).ProviderPath)
try {
    $entries = [Collections.Generic.Dictionary[string, object]]::new([StringComparer]::OrdinalIgnoreCase)
    $forbiddenPathPattern = '(?i)(^|/)(portable_config|\.git|DECODIR)(/|$)|jpeg2000-thread-cache\.json$|\.(pdb|map|log|tmp|bak|zip|7z|rar|dmp|lib|a|o|obj)$'
    foreach ($entry in $zip.Entries) {
        if (-not $entry.FullName.StartsWith($prefix, [StringComparison]::Ordinal) -or
            $entry.FullName.Contains('\') -or $entry.FullName -match '(^|/)\.\.?(/|$)') {
            throw "Unexpected release ZIP entry path: $($entry.FullName)"
        }
        $relPath = $entry.FullName.Substring($prefix.Length)
        if ($relPath -and $relPath -match $forbiddenPathPattern) {
            throw "Forbidden release ZIP entry: $($entry.FullName)"
        }
        if ($relPath -match '\.(exe|dll|lua)$' -and $entry.Length -eq 0) {
            throw "Zero-byte release ZIP binary or script: $($entry.FullName)"
        }
        if ($entries.ContainsKey($entry.FullName)) {
            throw "Duplicate release ZIP entry: $($entry.FullName)"
        }
        $entries.Add($entry.FullName, $entry)
    }

    $checked = 0
    foreach ($name in $canonical.Keys) {
        $entryName = $prefix + $name
        if (-not $entries.ContainsKey($entryName)) { throw "ZIP is missing required file: $entryName" }
        $path = $canonical[$name]
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Release build input is missing: $path" }
        $archiveHash = Get-EntryHash $entries[$entryName]
        $currentHash = Get-PathHash $path
        if ($archiveHash -ne $currentHash) {
            throw "ZIP payload differs from the current build/source: $name"
        }
        $checked++
    }

    # Packaging synchronizes the portable player after validation. Comparing
    # every bundled executable and DLL also catches stale runtime dependencies.
    foreach ($entry in $zip.Entries) {
        $relative = $entry.FullName.Substring($prefix.Length)
        if ($relative -notmatch '^[^/]+\.(exe|dll)$') { continue }
        $path = Join-Path $player $relative
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
            throw "Portable player is missing a ZIP binary: $relative"
        }
        if ((Get-EntryHash $entry) -ne (Get-PathHash $path)) {
            throw "ZIP payload differs from the portable player: $relative"
        }
        $checked++
    }

    $configName = $prefix + 'mpv/mpv.conf'
    if (-not $entries.ContainsKey($configName)) { throw 'ZIP is missing mpv/mpv.conf' }
    $reader = [IO.StreamReader]::new($entries[$configName].Open())
    try { $config = $reader.ReadToEnd() } finally { $reader.Dispose() }
    $requiredSettings = @('vd=jpeg2000_nvjpeg', 'hwdec=nvdec,d3d11va',
                          'hwdec-codecs=all', 'vo=gpu-next', 'gpu-api=d3d11',
                          'gpu-context=d3d11', 'nvapi-power=auto')
    $activeSettings = @($config -split "`r?`n" | ForEach-Object { $_.Trim() } |
                        Where-Object { $_ -and -not $_.StartsWith('#') })
    foreach ($setting in $requiredSettings) {
        if (@($activeSettings | Where-Object { $_ -ceq $setting }).Count -ne 1) {
            throw "ZIP configuration is missing required setting: $setting"
        }
    }
    foreach ($optionNote in @(
        '# Color hint for raw JPEG 2000 without JP2 color metadata: auto, container, or rgb.',
        '# Keep this off globally; vd-lavc-o is forwarded to every FFmpeg decoder.',
        '# vd-lavc-o=jp2_yuv_hint=auto')) {
        if ($config -notmatch [regex]::Escape($optionNote)) {
            throw "ZIP configuration is missing the JPEG 2000 color option note: $optionNote"
        }
    }
    if (@($activeSettings | Where-Object { $_ -cnotin $requiredSettings }).Count -gt 0) {
        throw 'ZIP configuration contains unexpected settings.'
    }
    $luaFiles = @($zip.Entries | Where-Object { $_.FullName -match '\.lua$' })
    if ($luaFiles.Count -ne 1 -or $luaFiles[0].FullName -cne ($prefix + 'scripts/jpeg2000_autotune.lua')) {
        throw 'ZIP does not contain exactly the reviewed JPEG 2000 Lua script.'
    }
    foreach ($relative in @('mpv/mpv.conf', 'scripts/jpeg2000_autotune.lua')) {
        $portablePath = Join-Path $player $relative
        if (-not (Test-Path -LiteralPath $portablePath -PathType Leaf) -or
            (Get-EntryHash $entries[$prefix + $relative]) -ne (Get-PathHash $portablePath)) {
            throw "ZIP payload differs from the portable player: $relative"
        }
        $checked++
    }
    $avcodecEntry = $entries[$prefix + 'avcodec-63.dll']
    $avcodecStream = $avcodecEntry.Open()
    $avcodecMem = [IO.MemoryStream]::new()
    try {
        $avcodecStream.CopyTo($avcodecMem)
        $avcodecText = [Text.Encoding]::GetEncoding(28591).GetString($avcodecMem.ToArray())
        if ($avcodecText.Contains('NVJ2K_FAULT_INJECTION') -or $avcodecText.Contains('NVJ2K_FI:')) {
            throw 'ZIP avcodec-63.dll contains fault-injection markers.'
        }
    } finally {
        $avcodecMem.Dispose()
        $avcodecStream.Dispose()
    }
    $checked++

    Write-Output "PASS: $checked ZIP payload comparisons match current build, source and portable player; configuration verified."
} finally {
    $zip.Dispose()
}
