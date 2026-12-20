param(
    [string]$ProjectRoot = ''
)

$ErrorActionPreference = 'Stop'
if (-not $ProjectRoot) { $ProjectRoot = Split-Path -Parent $PSScriptRoot }
$ProjectRoot = (Resolve-Path -LiteralPath $ProjectRoot -ErrorAction Stop).Path
$source = Join-Path $ProjectRoot 'src\ffmpeg-upstream'
$mirror = Join-Path $ProjectRoot 'mpv-ac4-repo'
$rootTemp = Join-Path $ProjectRoot 'tmp'
$work = Join-Path $rootTemp ('ffmpeg-patch-chain-' + [guid]::NewGuid().ToString('N'))
$tree = Join-Path $work 'source'
$archive = Join-Path $work 'base.tar'
$python = Join-Path $ProjectRoot 'msys64\ucrt64\bin\python.exe'
$patchNames = @(
    'ffmpeg-9.0.2-ac4.patch',
    'ffmpeg-9.0.2-nvjpeg2k.patch',
    'ffmpeg-9.0.2-libvvdec.patch',
    'ffmpeg-9.0.2-libdav2d.patch'
)

function Invoke-Git([string]$Directory, [string[]]$Arguments) {
    $previous = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        $result = @(& git -c "safe.directory=$Directory" -C $Directory @Arguments 2>&1)
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $previous }
    if ($code -ne 0) {
        throw "git $($Arguments -join ' ') failed (exit $code): $($result -join "`n")"
    }
    return @($result)
}

function Read-Normalized([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "Required source file is missing: $Path"
    }
    return [IO.File]::ReadAllText($Path).Replace("`r`n", "`n").Replace("`r", "`n")
}

if (-not (Test-Path -LiteralPath $rootTemp -PathType Container)) {
    throw "Workspace temporary directory is missing: $rootTemp"
}
if (-not (Test-Path -LiteralPath $python -PathType Leaf)) {
    throw "Python runtime is missing: $python"
}
try {
    New-Item -ItemType Directory -Path $tree -ErrorAction Stop | Out-Null
    Invoke-Git $source @('archive', '--format=tar', "--output=$archive", 'n9.0.2') | Out-Null
    & $python -c 'import sys,tarfile; t=tarfile.open(sys.argv[1]); t.extractall(sys.argv[2],filter=tarfile.data_filter); t.close()' $archive $tree
    if ($LASTEXITCODE -ne 0) { throw "Could not extract FFmpeg n9.0.2 (exit $LASTEXITCODE)" }

    $touched = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($name in $patchNames) {
        $patch = Join-Path $mirror "patches\$name"
        $patchText = Read-Normalized $patch
        if ($name -ne 'ffmpeg-9.0.2-libvvdec.patch') {
            $workspacePatch = Join-Path $ProjectRoot "patches\$name"
            if ($patchText -cne (Read-Normalized $workspacePatch)) {
                throw "Patch copies differ: $workspacePatch <> $patch"
            }
        }
        foreach ($match in [regex]::Matches($patchText, '(?m)^\+\+\+ b/([^\r\n]+)$')) {
            [void]$touched.Add($match.Groups[1].Value)
        }
        Invoke-Git $tree @('apply', '--check', $patch) | Out-Null
        Invoke-Git $tree @('apply', $patch) | Out-Null
        Write-Host "T67 applied $name"
    }

    $changed = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($item in (Invoke-Git $source @('diff', '--name-only', 'n9.0.2', '--'))) {
        $name = $item.ToString().Trim()
        if ($name) { [void]$changed.Add($name) }
    }
    if (-not $changed.SetEquals($touched)) {
        $missing = @($changed | Where-Object { -not $touched.Contains($_) })
        $extra = @($touched | Where-Object { -not $changed.Contains($_) })
        throw "Patch inventory differs from FFmpeg source. Missing: $($missing -join ', '); extra: $($extra -join ', ')"
    }
    foreach ($name in $touched) {
        $recreated = Join-Path $tree $name
        $actual = Join-Path $source $name
        if ((Read-Normalized $recreated) -cne (Read-Normalized $actual)) {
            throw "Patched file differs from active FFmpeg source: $name"
        }
    }
    Write-Host "T67 PASS: $($patchNames.Count) patches reproduce all $($touched.Count) changed FFmpeg files from n9.0.2"
} finally {
    if (Test-Path -LiteralPath $work -PathType Container) {
        $resolvedRoot = (Resolve-Path -LiteralPath $rootTemp).ProviderPath.TrimEnd('\')
        $resolvedWork = (Resolve-Path -LiteralPath $work).ProviderPath
        if ([IO.Path]::GetDirectoryName($resolvedWork) -eq $resolvedRoot -and
            [IO.Path]::GetFileName($resolvedWork) -match '^ffmpeg-patch-chain-[0-9a-f]{32}$') {
            Remove-Item -LiteralPath $resolvedWork -Recurse -Force
        } else {
            throw "Refusing to remove unexpected test directory: $resolvedWork"
        }
    }
}
