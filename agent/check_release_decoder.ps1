param(
    [string]$RuntimeDirectory = 'R:\install\bin',
    [string]$StageDirectory = ''
)

$ErrorActionPreference = 'Stop'

function Find-FaultMarker([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    $text = [Text.Encoding]::ASCII.GetString($bytes)
    foreach ($marker in @('NVJ2K_FAULT_INJECTION', 'NVJ2K_FI')) {
        if ($text.IndexOf($marker, [StringComparison]::Ordinal) -ge 0) {
            return $marker
        }
    }
    return $null
}

$files = [Collections.Generic.List[object]]::new()
foreach ($directory in @($RuntimeDirectory, $StageDirectory)) {
    if (-not $directory) { continue }
    if (-not (Test-Path -LiteralPath $directory -PathType Container)) {
        if ($directory -eq $RuntimeDirectory) { throw "Release runtime directory is missing: $directory" }
        throw "Release staging directory is missing: $directory"
    }
    Get-ChildItem -LiteralPath $directory -Filter '*.dll' -File -Recurse |
        ForEach-Object { $files.Add($_) }
}

$root = Split-Path -Parent $PSScriptRoot
$codePaths = @(
    'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c',
    'R:\patches\ffmpeg-9.0.2-nvjpeg2k.patch',
    'R:\mpv-ac4-repo\src\nvjpeg2kdec.c',
    'R:\mpv-ac4-repo\patches\ffmpeg-9.0.2-nvjpeg2k.patch'
)
foreach ($path in $codePaths) {
    if (Test-Path -LiteralPath $path -PathType Leaf) {
        $files.Add((Get-Item -LiteralPath $path))
    }
}

$found = [Collections.Generic.List[string]]::new()
foreach ($file in $files) {
    $marker = Find-FaultMarker $file.FullName
    if ($marker) { $found.Add("$($file.FullName): $marker") }
}

if ($found.Count) {
    $found | ForEach-Object { Write-Output "FAIL: fault-injection marker found in $_" }
    exit 1
}

Write-Output ("PASS: no NVJ2K fault-injection markers in {0} runtime/staged DLL and source/patch file(s)" -f $files.Count)
exit 0
