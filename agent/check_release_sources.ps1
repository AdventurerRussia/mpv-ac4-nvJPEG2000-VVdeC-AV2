param(
    [ValidateSet('Sources', 'Snapshot', 'Publish')]
    [string]$Mode = 'Snapshot',
    [string]$ProjectRoot = ''
)

$ErrorActionPreference = 'Stop'
if (-not $ProjectRoot) { $ProjectRoot = Split-Path -Parent $PSScriptRoot }
$ProjectRoot = (Resolve-Path -LiteralPath $ProjectRoot -ErrorAction Stop).Path
$ffmpeg = Join-Path $ProjectRoot 'src\ffmpeg-upstream'
$mpv = Join-Path $ProjectRoot 'src\mpv'
$mirror = Join-Path $ProjectRoot 'mpv-ac4-repo'

function Invoke-GitChecked([string]$Repository, [string[]]$GitArgs) {
    if (-not (Test-Path -LiteralPath $Repository -PathType Container)) {
        throw "Required repository is missing: $Repository"
    }
    $previous = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        $output = @(& git -c "safe.directory=$Repository" -C $Repository @GitArgs 2>&1)
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $previous }
    if ($code -ne 0) { throw "Git check failed in $Repository (exit $code): $($output -join ' ')" }
    return $output
}

function Assert-Clean([string]$Repository, [string]$Name) {
    if (-not (Test-Path -LiteralPath (Join-Path $Repository '.git'))) {
        throw "$Name repository metadata is missing: $Repository"
    }
    $inside = @(Invoke-GitChecked $Repository @('rev-parse', '--is-inside-work-tree'))
    if ($inside.Count -ne 1 -or $inside[0].ToString().Trim() -ne 'true') {
        throw "$Name is not a valid Git working tree: $Repository"
    }
    # Git can hide edits to paths marked assume-unchanged or skip-worktree
    # from status. A release must never rely on such an incomplete status.
    $hidden = @(Invoke-GitChecked $Repository @('ls-files', '-v') | Where-Object {
        $_.ToString() -cmatch '^([a-z]|S) '
    })
    if ($hidden.Count) {
        throw "$Name has assume-unchanged or skip-worktree paths:`n$($hidden -join "`n")"
    }
    # Include staged, unstaged and untracked files. Ignored build artifacts are
    # excluded by Git; generated binaries are checked separately at packaging.
    $status = @(Invoke-GitChecked $Repository @('status', '--porcelain=v1', '--untracked-files=all', '--ignore-submodules=none'))
    if ($status.Count -gt 0) {
        throw "$Name has uncommitted changes:`n$($status -join "`n")"
    }
    Write-Host "PASS: $Name repository is clean"
}

function Read-Normalized([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { throw "Required release input is missing: $Path" }
    return [IO.File]::ReadAllText($Path).Replace("`r`n", "`n").Replace("`r", "`n")
}

function Assert-SameText([string]$Left, [string]$Right) {
    if ((Read-Normalized $Left) -cne (Read-Normalized $Right)) {
        throw "Release input differs from mirror: $Left <> $Right"
    }
}

Assert-Clean $ffmpeg 'FFmpeg'
Assert-Clean $mpv 'mpv'
if ($Mode -eq 'Sources') { exit 0 }
if (-not (Test-Path -LiteralPath (Join-Path $mirror '.git'))) {
    throw "Release mirror repository metadata is missing: $mirror"
}

$expectedSrcNames = @('ac4_parser.c','ac4dec.c','ac4dec_data.h','av2_parser.c',
                      'kbdwin.h','libdav2d.c','libvvdec.c','nvjpeg2kdec.c',
                      'nvjpeg2k_loader.h','nvjpeg2k_pack.h')
foreach ($name in $expectedSrcNames) {
    Assert-SameText (Join-Path $ffmpeg "libavcodec\$name") (Join-Path $mirror "src\$name")
}
$extraMirrorSrc = @(Get-ChildItem -LiteralPath (Join-Path $mirror 'src') -File |
    Where-Object { $_.Name -notin $expectedSrcNames })
if ($extraMirrorSrc.Count -gt 0) {
    throw "Mirror src/ contains unexpected file(s): $(($extraMirrorSrc | ForEach-Object Name) -join ', ')"
}
$sharedPatchNames = @('ffmpeg-9.0.2-nvjpeg2k.patch','ffmpeg-9.0.2-ac4.patch',
                      'ffmpeg-9.0.2-libdav2d.patch','mpv-0.42.0-libvvdec-priority.patch',
                      'mpv-0.42.0-dav1d-priority.patch',
                      'mpv-0.42.0-nvjpeg2k-zero-copy.patch','mpv-0.42.0-nvapi-power-profile.patch',
                      'mpv-0.42.0-av2.patch',
                      'mpv-0.42.0-cuda-d3d11-interop.patch')
foreach ($name in $sharedPatchNames) {
    Assert-SameText (Join-Path $ProjectRoot "patches\$name") (Join-Path $mirror "patches\$name")
}
$extraRootPatches = @(Get-ChildItem -LiteralPath (Join-Path $ProjectRoot 'patches') -Filter '*.patch' -File |
    Where-Object { $_.Name -notin $sharedPatchNames })
if ($extraRootPatches.Count -gt 0) {
    throw "Root patches/ contains unexpected patch file(s): $(($extraRootPatches | ForEach-Object Name) -join ', ')"
}
$allowedMirrorPatches = $sharedPatchNames + @('ffmpeg-9.0.2-libvvdec.patch')
$extraMirrorPatches = @(Get-ChildItem -LiteralPath (Join-Path $mirror 'patches') -Filter '*.patch' -File |
    Where-Object { $_.Name -notin $allowedMirrorPatches })
if ($extraMirrorPatches.Count -gt 0) {
    throw "Mirror patches/ contains unexpected patch file(s): $(($extraMirrorPatches | ForEach-Object Name) -join ', ')"
}

# Reconstruct the JPEG 2000 patch from the clean checked-out source, without
# rewriting either copy. Index hashes may differ with Git line-ending settings;
# they are informational, so compare every other line of the patch.
$previous = $ErrorActionPreference
try {
    $ErrorActionPreference = 'Continue'
    $diff = @(& git -c "safe.directory=$ffmpeg" -c core.safecrlf=false -C $ffmpeg diff --no-ext-diff n9.0.2 -- libavcodec/nvjpeg2kdec.c libavcodec/nvjpeg2k_loader.h libavutil/hwcontext_cuda.c libavutil/hwcontext_cuda.h 2>&1)
    $diffCode = $LASTEXITCODE
    $header = @(& git -c "safe.directory=$ffmpeg" -c core.safecrlf=false -C $ffmpeg diff --no-index -- /dev/null libavcodec/nvjpeg2k_pack.h 2>&1)
    $headerCode = $LASTEXITCODE
} finally { $ErrorActionPreference = $previous }
if ($diffCode -ne 0 -or $headerCode -ne 1 -or -not $diff.Count -or -not $header.Count) {
    throw "Unable to reproduce JPEG 2000 patch (diff=$diffCode header=$headerCode)"
}
$generated = @($diff + $header | ForEach-Object { ($_.ToString() -replace "`r$", '') -replace '[ \t]+$', '' } |
    Where-Object { $_ -notmatch '^index [0-9a-f]+\.\.[0-9a-f]+(?: [0-7]+)?$' })
$patchPath = Join-Path $mirror 'patches\ffmpeg-9.0.2-nvjpeg2k.patch'
$savedAll = @((Read-Normalized $patchPath) -split "`n" | Where-Object { $_ -notmatch '^index [0-9a-f]+\.\.[0-9a-f]+(?: [0-7]+)?$' })
# The central FFmpeg registration hunks belong to the nvJPEG2000 patch, but
# also touch files that are changed by AC-4/VVdeC/dav2d patches. Compare the
# generated decoder diff after dropping those two explicit registration
# sections; T67 and T74 verify their placement and final source parity.
$saved = [Collections.Generic.List[string]]::new()
$skipSection = $false
foreach ($line in $savedAll) {
    if ($line -match '^diff --git a/(libavcodec/Makefile|libavcodec/allcodecs\.c) b/\1$') {
        $skipSection = $true
        continue
    }
    if ($line -match '^diff --git ') { $skipSection = $false }
    if (-not $skipSection) { $saved.Add($line) }
}
$saved = @($saved)
if ($saved.Count -gt 0 -and $saved[-1] -eq '') {
    $saved = if ($saved.Count -gt 1) { @($saved[0..($saved.Count - 2)]) } else { @() }
}
if (($generated -join "`n") -cne ($saved -join "`n")) {
    throw 'JPEG 2000 patch does not reproduce the current committed FFmpeg source.'
}
Write-Host 'PASS: decoder snapshots and JPEG 2000 patch match committed FFmpeg sources'

# T27 applies the full mpv patch chain to its clean base and compares the
# result with the current source, including patch inventory and mirror parity.
$chain = Join-Path $ProjectRoot 'tests\test_t27_mpvs_patch_chain.ps1'
if (-not (Test-Path -LiteralPath $chain -PathType Leaf)) { throw "Missing mpv patch-chain test: $chain" }
& (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File $chain
if ($LASTEXITCODE -ne 0) { throw "mpv patch-chain/source parity check failed (exit $LASTEXITCODE)" }

# Verify every changed FFmpeg source file is recreated by the complete
# published patch chain, not merely by the decoder-specific patch.
$ffmpegChain = Join-Path $ProjectRoot 'tests\test_t67_ffmpeg_patch_chain.ps1'
if (-not (Test-Path -LiteralPath $ffmpegChain -PathType Leaf)) { throw "Missing FFmpeg patch-chain test: $ffmpegChain" }
& (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File $ffmpegChain -ProjectRoot $ProjectRoot
if ($LASTEXITCODE -ne 0) { throw "FFmpeg patch-chain/source parity check failed (exit $LASTEXITCODE)" }

$patchSeparation = Join-Path $ProjectRoot 'tests\test_t74_patch_separation.ps1'
if (-not (Test-Path -LiteralPath $patchSeparation -PathType Leaf)) { throw "Missing patch-separation test: $patchSeparation" }
& (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File $patchSeparation
if ($LASTEXITCODE -ne 0) { throw "Patch separation check failed (exit $LASTEXITCODE)" }

# The workspace itself is not a Git repository; check every tracked mirrored
# test and helper against its workspace source so uncommitted edits cannot hide
# behind a clean release mirror. In Publish mode the mirror must itself be clean.
$paths = @(Invoke-GitChecked $mirror @('ls-files', '--', 'agent', 'tests'))
foreach ($path in $paths) {
    $relative = $path.ToString().Trim()
    if (-not $relative) { continue }
    Assert-SameText (Join-Path $ProjectRoot $relative) (Join-Path $mirror $relative)
}
# New workspace scripts are not visible to Git in this non-repository root.
# Refuse publication until each source file is present and equal in the mirror;
# never add them automatically on behalf of the user.
foreach ($directory in @('agent', 'tests')) {
    $workspaceDir = Join-Path $ProjectRoot $directory
    if (-not (Test-Path -LiteralPath $workspaceDir -PathType Container)) {
        throw "Release source directory is missing: $workspaceDir"
    }
    $extensions = if ($directory -eq 'agent') { @('.ps1', '.py') } else { @('.ps1', '.py', '.c', '.h', '.sh', '.lua') }
    foreach ($file in @(Get-ChildItem -LiteralPath $workspaceDir -File | Where-Object { $_.Extension -in $extensions })) {
        Assert-SameText $file.FullName (Join-Path $mirror "$directory\$($file.Name)")
    }
}
Assert-SameText (Join-Path $ProjectRoot 'GEMINI.md') (Join-Path $mirror 'GEMINI.md')
Assert-SameText (Join-Path $ProjectRoot 'MPV PLAYER AC-4\scripts\jpeg2000_autotune.lua') (Join-Path $mirror 'scripts\jpeg2000_autotune.lua')
if ($Mode -eq 'Publish') { Assert-Clean $mirror 'Release mirror' }
Write-Host "PASS: release source guard ($Mode)"
