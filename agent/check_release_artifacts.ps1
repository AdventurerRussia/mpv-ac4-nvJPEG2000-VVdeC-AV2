param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^\d+\.\d+\.\d+$')]
    [string]$Version,
    [Parameter(Mandatory = $true)]
    [string]$MpvPath,
    [Parameter(Mandatory = $true)]
    [string]$FfmpegPath,
    [Parameter(Mandatory = $true)]
    [string]$FfprobePath,
    [Parameter(Mandatory = $true)]
    [string]$RuntimeDirectory,
    [string]$NotesPath = '',
    [switch]$IsolatedRuntime
)

$ErrorActionPreference = 'Stop'

if (-not $NotesPath) {
    $workspaceRoot = Split-Path -Parent $PSScriptRoot
    $candidates = @(
        (Join-Path $workspaceRoot "mpv-ac4-repo\docs\releases\release_notes_$Version.md"),
        (Join-Path $workspaceRoot "docs\releases\release_notes_$Version.md")
    )
    $NotesPath = $candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
}
if (-not $NotesPath -or -not (Test-Path -LiteralPath $NotesPath -PathType Leaf)) {
    throw "Release notes for $Version were not found."
}
foreach ($binaryPath in @($MpvPath, $FfmpegPath, $FfprobePath)) {
    if (-not (Test-Path -LiteralPath $binaryPath -PathType Leaf)) {
        throw "Release binary is missing: $binaryPath"
    }
}
if (-not (Test-Path -LiteralPath $RuntimeDirectory -PathType Container)) {
    throw "FFmpeg runtime directory is missing: $RuntimeDirectory"
}

$notes = [System.IO.File]::ReadAllText($NotesPath, [System.Text.Encoding]::UTF8)
$mpvNotes = [regex]::Match($notes, '(?m)^- \*\*mpv\*\*:\s*(.+?)\s*$')
$ffmpegNotes = [regex]::Match($notes, '(?m)^- \*\*FFmpeg\*\*:\s*(.+?)\s*$')
if (-not $mpvNotes.Success -or -not $ffmpegNotes.Success) {
    throw 'Release notes must include the exact mpv and FFmpeg component versions.'
}
$expectedMpv = $mpvNotes.Groups[1].Value.Trim() -replace '\.$', ''
$expectedFfmpeg = ($ffmpegNotes.Groups[1].Value.Trim() -split '\s*/')[0].Trim()
$codecMatch = [regex]::Match($ffmpegNotes.Groups[1].Value, 'libavcodec\s+(\d+)')
if (-not $codecMatch.Success) {
    throw 'Release notes must include the libavcodec ABI major version.'
}
$expectedCodecMajor = $codecMatch.Groups[1].Value

function Assert-ValidPeX64 {
    param([Parameter(Mandatory = $true)][string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "Release binary is missing: $Path"
    }
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 512 -or $bytes[0] -ne 0x4D -or $bytes[1] -ne 0x5A) {
        throw "Release binary is not a valid PE executable/DLL (bad MZ header): $Path"
    }
    $peOffset = [BitConverter]::ToInt32($bytes, 0x3C)
    if ($peOffset -lt 0 -or $peOffset + 6 -gt $bytes.Length) {
        throw "Release binary has an invalid PE header offset: $Path"
    }
    if ($bytes[$peOffset] -ne 0x50 -or $bytes[$peOffset + 1] -ne 0x45 -or
        $bytes[$peOffset + 2] -ne 0 -or $bytes[$peOffset + 3] -ne 0) {
        throw "Release binary is not a valid PE executable/DLL (bad PE signature): $Path"
    }
    $machine = [BitConverter]::ToUInt16($bytes, $peOffset + 4)
    if ($machine -ne 0x8664) {
        throw ("Release binary is not x64 (machine=0x{0:X4}): {1}" -f $machine, $Path)
    }
}

$pathEntries = @(
    (Split-Path -Parent $MpvPath),
    (Split-Path -Parent $FfmpegPath),
    $RuntimeDirectory
)
if (-not $IsolatedRuntime) {
    $pathEntries += @('R:\install\bin', 'R:\mpv-build-cuda-short', 'R:\msys64\ucrt64\bin')
}
$pathEntries = @($pathEntries | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Container) })
$oldPath = $env:PATH
try {
    if ($IsolatedRuntime) {
        $env:PATH = (($pathEntries | Select-Object -Unique) -join ';') + ";$env:SystemRoot\System32;$env:SystemRoot"
    } else {
        $env:PATH = (($pathEntries | Select-Object -Unique) -join ';') + ';' + $oldPath
    }
    $mpvOutput = @(& $MpvPath '--version' 2>&1 | ForEach-Object { $_.ToString() })
    $mpvExit = $LASTEXITCODE
    $ffmpegOutput = @(& $FfmpegPath '-hide_banner' '-version' 2>&1 | ForEach-Object { $_.ToString() })
    $ffmpegExit = $LASTEXITCODE
    $ffprobeOutput = @(& $FfprobePath '-hide_banner' '-version' 2>&1 | ForEach-Object { $_.ToString() })
    $ffprobeExit = $LASTEXITCODE
} finally {
    $env:PATH = $oldPath
}

if ($mpvExit -ne 0) {
    throw "mpv version check failed (exit $mpvExit): $($mpvOutput -join ' ')"
}
if ($ffmpegExit -ne 0) {
    throw "FFmpeg version check failed (exit $ffmpegExit): $($ffmpegOutput -join ' ')"
}
if ($ffprobeExit -ne 0) {
    throw "FFprobe version check failed (exit $ffprobeExit): $($ffprobeOutput -join ' ')"
}

$mpvLine = $mpvOutput | Where-Object { $_ -match '^mpv\s+' } | Select-Object -First 1
$mpvVersionMatch = [regex]::Match([string]$mpvLine, '^mpv\s+(\S+)')
$mpvFfmpegLine = $mpvOutput | Where-Object { $_ -match '^FFmpeg version:\s*' } | Select-Object -First 1
$mpvFfmpegMatch = [regex]::Match([string]$mpvFfmpegLine, '^FFmpeg version:\s*(\S+)')
$ffmpegLine = $ffmpegOutput | Where-Object { $_ -match '^ffmpeg version\s+' } | Select-Object -First 1
$ffmpegVersionMatch = [regex]::Match([string]$ffmpegLine, '^ffmpeg version\s+(\S+)')
$codecLine = $ffmpegOutput | Where-Object { $_ -match '^libavcodec\s+' } | Select-Object -First 1
$codecVersionMatch = [regex]::Match([string]$codecLine, '^libavcodec\s+(\d+)')
$ffprobeLine = $ffprobeOutput | Where-Object { $_ -match '^ffprobe version\s+' } | Select-Object -First 1
$ffprobeVersionMatch = [regex]::Match([string]$ffprobeLine, '^ffprobe version\s+(\S+)')

if (-not $mpvVersionMatch.Success -or $mpvVersionMatch.Groups[1].Value -ne $expectedMpv) {
    throw "mpv version mismatch: release notes expect '$expectedMpv'; binary reports '$mpvLine'."
}
if (-not $ffmpegVersionMatch.Success -or $ffmpegVersionMatch.Groups[1].Value -ne $expectedFfmpeg) {
    throw "FFmpeg version mismatch: release notes expect '$expectedFfmpeg'; binary reports '$ffmpegLine'."
}
if (-not $ffprobeVersionMatch.Success -or $ffprobeVersionMatch.Groups[1].Value -ne $expectedFfmpeg) {
    throw "FFprobe version mismatch: release notes expect '$expectedFfmpeg'; binary reports '$ffprobeLine'."
}
if (-not $codecVersionMatch.Success -or $codecVersionMatch.Groups[1].Value -ne $expectedCodecMajor) {
    throw "libavcodec ABI mismatch: release notes expect major '$expectedCodecMajor'; FFmpeg reports '$codecLine'."
}
if (-not $mpvFfmpegMatch.Success -or $mpvFfmpegMatch.Groups[1].Value -ne $expectedFfmpeg) {
    throw "mpv was built against a different FFmpeg: release expects '$expectedFfmpeg'; mpv reports '$mpvFfmpegLine'."
}

$coreFfmpegDlls = @(
    'avcodec-63.dll', 'avdevice-63.dll', 'avfilter-12.dll', 'avformat-63.dll',
    'avutil-61.dll', 'swresample-7.dll', 'swscale-10.dll'
)
foreach ($binaryPath in @($MpvPath, $FfmpegPath, $FfprobePath)) {
    Assert-ValidPeX64 -Path $binaryPath
}
foreach ($extraDll in @('libvvdec.dll', 'nvjpeg2k_0.dll')) {
    Assert-ValidPeX64 -Path (Join-Path $RuntimeDirectory $extraDll)
}
foreach ($dllName in $coreFfmpegDlls) {
    $dllPath = Join-Path $RuntimeDirectory $dllName
    Assert-ValidPeX64 -Path $dllPath
    $productVersion = [Diagnostics.FileVersionInfo]::GetVersionInfo($dllPath).ProductVersion
    if ($productVersion -ne $expectedFfmpeg) {
        throw "FFmpeg DLL version mismatch: $dllName reports '$productVersion'; release expects '$expectedFfmpeg'."
    }
}

Write-Host "PASS: mpv $expectedMpv, FFmpeg/FFprobe $expectedFfmpeg, and all core x64 PE binaries/DLLs match the v$Version release notes." -ForegroundColor Green
