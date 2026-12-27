$ErrorActionPreference = 'Stop'

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$mpvRepo = Join-Path $root 'src\mpv'
$patchRoot = Join-Path $root 'patches'
$tempRoot = Join-Path $root 'tmp'
$worktree = Join-Path $tempRoot ("mpv-patch-chain-" + [guid]::NewGuid().ToString('N'))
$patches = @(
    (Join-Path $patchRoot 'mpv-0.42.0-libvvdec-priority.patch'),
    (Join-Path $patchRoot 'mpv-0.42.0-dav1d-priority.patch'),
    (Join-Path $patchRoot 'mpv-0.42.0-nvjpeg2k-zero-copy.patch'),
    (Join-Path $patchRoot 'mpv-0.42.0-nvapi-power-profile.patch'),
    (Join-Path $patchRoot 'mpv-0.42.0-av2.patch'),
    (Join-Path $patchRoot 'mpv-0.42.0-cuda-d3d11-interop.patch')
)
$expected = @($patches | ForEach-Object { [IO.Path]::GetFileName($_) })
$expectedSourcePaths = @(
    'common/codecs.c',
    'demux/demux_lavf.c',
    'demux/demux_mkv.c',
    'meson.build',
    'options/options.c',
    'options/options.h',
    'player/main.c',
    'player/nvapi_pstate.c',
    'player/nvapi_pstate.h',
    'player/video.c',
    'video/decode/vd_lavc.c',
    'video/out/hwdec/hwdec_cuda.c',
    'video/out/hwdec/hwdec_cuda.h',
    'video/out/hwdec/hwdec_cuda_d3d11.c',
    'video/out/hwdec/hwdec_cuda_gl.c',
    'video/out/hwdec/hwdec_cuda_vk.c'
)

function Get-Sha256Hex([string]$LiteralPath) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        return ([BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($LiteralPath))).Replace('-', '')).ToUpperInvariant()
    } finally {
        $sha.Dispose()
    }
}
$actual = @(Get-ChildItem -LiteralPath $patchRoot -Filter 'mpv-*.patch' -File | Select-Object -ExpandProperty Name)
$published = @(Get-ChildItem -LiteralPath (Join-Path $root 'mpv-ac4-repo\patches') -Filter 'mpv-*.patch' -File)
if ($actual.Count -ne $expected.Count -or $published.Count -ne $expected.Count -or
    (Compare-Object $expected $actual) -or (Compare-Object $expected $published.Name)) {
    throw 'T27 patch inventory differs from the explicit release order'
}

foreach ($patch in $patches) {
    if (-not (Test-Path -LiteralPath $patch)) {
        throw "T27 missing patch: $patch"
    }
    $text = Get-Content -LiteralPath $patch -Raw
    if ($text -match '(?m)^(warning:|.*LF will be replaced by CRLF)') {
        throw "T27 patch contains captured tool diagnostics: $patch"
    }
    $mirror = Join-Path $root "mpv-ac4-repo\patches\$([IO.Path]::GetFileName($patch))"
    if ((Get-Sha256Hex $patch) -cne (Get-Sha256Hex $mirror)) {
        throw "T27 local patch differs from its release mirror: $patch"
    }
}

$d3d11Patch = Get-Content -LiteralPath $patches[5] -Raw
$allowed = @('meson.build', 'video/out/hwdec/hwdec_cuda.c', 'video/out/hwdec/hwdec_cuda.h',
    'video/out/hwdec/hwdec_cuda_d3d11.c', 'video/out/hwdec/hwdec_cuda_gl.c', 'video/out/hwdec/hwdec_cuda_vk.c')
$headers = @($d3d11Patch -split '\r?\n' | Where-Object { $_ -match '^diff --git ' })
foreach ($header in $headers) {
    if ($header -notmatch '^diff --git a/([^ ]+) b/([^ ]+)$' -or
        $Matches[1] -cne $Matches[2] -or $Matches[1] -cnotin $allowed) {
        throw "T27 CUDA-D3D11 patch has an unexpected hunk: $header"
    }
}

$av2Patch = Get-Content -LiteralPath $patches[4] -Raw
$av2Headers = @($av2Patch -split '\r?\n' | Where-Object { $_ -match '^diff --git ' })
if ((Compare-Object @('diff --git a/demux/demux_mkv.c b/demux/demux_mkv.c',
                      'diff --git a/demux/demux_lavf.c b/demux/demux_lavf.c') $av2Headers)) {
    throw 'T27 AV2 patch must contain only the Matroska and lavf demuxer hunks'
}

New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null
# Pin the clean upstream base used by the current six patch files. Keeping
# this explicit makes the patch-chain test independent of a moving remote.
$base = (& git -c "safe.directory=$mpvRepo" -C $mpvRepo rev-parse 'b7b815eabe3beb235afb02a209cd080a5053eca3' 2>&1).Trim()
if ($LASTEXITCODE -ne 0 -or -not $base) {
    throw 'T27 could not resolve the clean mpv patch base'
}

try {
    New-Item -ItemType Directory -Path $worktree | Out-Null
    $archive = Join-Path $worktree 'base.tar'
    & git -c "safe.directory=$mpvRepo" -C $mpvRepo archive --format=tar "--output=$archive" $base
    if ($LASTEXITCODE -ne 0) {
        throw 'T27 could not archive the clean mpv revision'
    }
    & tar.exe -xf $archive -C $worktree
    if ($LASTEXITCODE -ne 0) { throw 'T27 could not extract the clean mpv revision' }

    foreach ($patch in $patches) {
        $checkOutput = & git -c "safe.directory=$worktree" -C $worktree apply --check -- $patch 2>&1
        if ($LASTEXITCODE -ne 0) {
            throw "T27 git apply --check failed for $([IO.Path]::GetFileName($patch)): $($checkOutput -join ' ')"
        }
        $applyOutput = & git -c "safe.directory=$worktree" -C $worktree apply --whitespace=error -- $patch 2>&1
        if ($LASTEXITCODE -ne 0) {
            throw "T27 git apply failed for $([IO.Path]::GetFileName($patch)): $($applyOutput -join ' ')"
        }
    }

    $changedPaths = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($patch in $patches) {
        foreach ($line in [IO.File]::ReadAllLines($patch)) {
            if ($line -match '^diff --git a/([^ ]+) b/([^ ]+)$') {
                if ($Matches[1] -cne $Matches[2]) {
                    throw "T27 patch renames are not supported by the source parity check: $line"
                }
                [void]$changedPaths.Add($Matches[1])
            }
        }
    }

    $expectedPathSet = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($path in $expectedSourcePaths) { [void]$expectedPathSet.Add($path) }
    $missingPatchPaths = @($expectedPathSet | Where-Object { -not $changedPaths.Contains($_) })
    $unexpectedPatchPaths = @($changedPaths | Where-Object { -not $expectedPathSet.Contains($_) })
    if ($missingPatchPaths.Count -gt 0 -or $unexpectedPatchPaths.Count -gt 0) {
        throw "T27 patch inventory differs from the release allowlist. Missing: $($missingPatchPaths -join ', '); unexpected: $($unexpectedPatchPaths -join ', ')"
    }

    $sourceMismatches = [System.Collections.Generic.List[string]]::new()
    foreach ($relativePath in $expectedSourcePaths) {
        $relativeWindowsPath = $relativePath.Replace('/', [IO.Path]::DirectorySeparatorChar)
        $patchedPath = Join-Path $worktree $relativeWindowsPath
        $sourcePath = Join-Path $mpvRepo $relativeWindowsPath
        if (-not (Test-Path -LiteralPath $patchedPath) -or -not (Test-Path -LiteralPath $sourcePath)) {
            throw "T27 patch result or current source is missing: $relativePath"
        }

        $patchedText = [IO.File]::ReadAllText($patchedPath)
        $patchedText = ($patchedText -replace "`r`n", "`n") -replace "`r", "`n"
        $sourceText = [IO.File]::ReadAllText($sourcePath)
        $sourceText = ($sourceText -replace "`r`n", "`n") -replace "`r", "`n"
        if ($patchedText -cne $sourceText) {
            $sourceMismatches.Add($relativePath)
        }
    }
    if ($sourceMismatches.Count -gt 0) {
        throw "T27 applied patch output differs from current mpv source: $($sourceMismatches -join ', ')"
    }

    Write-Output 'T27 PASS: mpv patches apply in order and recreate all patched source files'
    exit 0
}
finally {
    if (Test-Path -LiteralPath $worktree) {
        $resolved = (Resolve-Path -LiteralPath $worktree).ProviderPath
        if ([IO.Path]::GetDirectoryName($resolved) -eq (Resolve-Path -LiteralPath $tempRoot).ProviderPath) {
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}
