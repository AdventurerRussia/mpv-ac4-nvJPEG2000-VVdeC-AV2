$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$guard = Join-Path $root 'agent\check_release_sources.ps1'
$tempRoot = Join-Path $root 'tmp'
$fixture = Join-Path $tempRoot ('release-source-guard-' + [guid]::NewGuid().ToString('N'))
$powershell = (Get-Command powershell.exe).Source
New-Item -ItemType Directory -Path $fixture -Force | Out-Null

function Invoke-FixtureGit([string]$Repo, [string[]]$GitArgs) {
    $previous = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        $out = @(& git -c "safe.directory=$Repo" -C $Repo @GitArgs 2>&1)
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $previous }
    if ($code -ne 0) { throw "Git fixture failed: $($GitArgs -join ' '): $($out -join ' ')" }
}
function Check([string]$Label, [bool]$ExpectPass, [string]$ExpectedText = '', [string]$Mode = 'Sources') {
    $previous = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        $out = @(& $powershell -NoProfile -ExecutionPolicy Bypass -File $guard -ProjectRoot $fixture -Mode $Mode 2>&1)
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $previous }
    $text = ($out | ForEach-Object { $_.ToString() }) -join "`n"
    if (($code -eq 0) -ne $ExpectPass -or ($ExpectedText -and $text -notmatch $ExpectedText)) {
        throw "${Label}: unexpected guard result (exit $code): $text"
    }
    Write-Host "PASS $Label"
}

try {
    foreach ($name in @('ffmpeg-upstream', 'mpv')) {
        $repo = Join-Path $fixture "src\$name"
        New-Item -ItemType Directory -Path $repo -Force | Out-Null
        Invoke-FixtureGit $repo @('init', '-q')
        [IO.File]::WriteAllText((Join-Path $repo 'source.c'), "original`n")
        Invoke-FixtureGit $repo @('add', '--', 'source.c')
        Invoke-FixtureGit $repo @('-c', 'user.name=Release guard test', '-c', 'user.email=guard@example.invalid', 'commit', '-q', '-m', 'fixture')
    }
    $ffmpeg = Join-Path $fixture 'src\ffmpeg-upstream'
    $mpv = Join-Path $fixture 'src\mpv'
    $file = Join-Path $ffmpeg 'source.c'
    Check 'clean repositories accepted' $true
    [IO.File]::WriteAllText($file, "changed`n")
    Check 'unstaged FFmpeg edit blocked' $false 'FFmpeg has uncommitted changes'
    Invoke-FixtureGit $ffmpeg @('add', '--', 'source.c')
    Check 'staged FFmpeg edit blocked' $false 'FFmpeg has uncommitted changes'
    Invoke-FixtureGit $ffmpeg @('reset', '-q', 'HEAD', '--', 'source.c')
    [IO.File]::WriteAllText($file, "original`n")
    [IO.File]::WriteAllText((Join-Path $ffmpeg 'untracked.c'), "new`n")
    Check 'untracked FFmpeg source blocked' $false 'FFmpeg has uncommitted changes'
    Remove-Item -LiteralPath (Join-Path $ffmpeg 'untracked.c') -Force
    [IO.File]::WriteAllText((Join-Path $mpv 'source.c'), "changed`n")
    Check 'unstaged mpv edit blocked' $false 'mpv has uncommitted changes'
    [IO.File]::WriteAllText((Join-Path $mpv 'source.c'), "original`n")
    [IO.File]::WriteAllText((Join-Path $mpv 'untracked.c'), "new`n")
    Check 'untracked mpv source blocked' $false 'mpv has uncommitted changes'
    Remove-Item -LiteralPath (Join-Path $mpv 'untracked.c') -Force
    Invoke-FixtureGit $ffmpeg @('update-index', '--assume-unchanged', '--', 'source.c')
    [IO.File]::WriteAllText($file, "hidden change`n")
    Check 'assume-unchanged FFmpeg path blocked' $false 'assume-unchanged or skip-worktree'
    Invoke-FixtureGit $ffmpeg @('update-index', '--no-assume-unchanged', '--', 'source.c')
    [IO.File]::WriteAllText($file, "original`n")
    Invoke-FixtureGit $mpv @('update-index', '--skip-worktree', '--', 'source.c')
    [IO.File]::WriteAllText((Join-Path $mpv 'source.c'), "hidden change`n")
    Check 'skip-worktree mpv path blocked' $false 'assume-unchanged or skip-worktree'
    Invoke-FixtureGit $mpv @('update-index', '--no-skip-worktree', '--', 'source.c')
    [IO.File]::WriteAllText((Join-Path $mpv 'source.c'), "original`n")
    Rename-Item -LiteralPath (Join-Path $mpv '.git') -NewName 'git-hidden'
    Check 'missing repository metadata blocked' $false 'metadata is missing'
    Rename-Item -LiteralPath (Join-Path $mpv 'git-hidden') -NewName '.git'
    Check 'clean state restored' $true

    # Construct a tiny committed source tree and release mirror so Snapshot
    # and Publish are checked without touching the actual project or GitHub.
    Invoke-FixtureGit $ffmpeg @('tag', 'n9.0.2')
    $names = @('ac4_parser.c','ac4dec.c','ac4dec_data.h','av2_parser.c',
        'kbdwin.h','libdav2d.c','libvvdec.c','nvjpeg2kdec.c','nvjpeg2k_loader.h','nvjpeg2k_pack.h')
    $codecDir = Join-Path $ffmpeg 'libavcodec'
    New-Item -ItemType Directory -Path $codecDir -Force | Out-Null
    foreach ($name in $names) { [IO.File]::WriteAllText((Join-Path $codecDir $name), "fixture $name`n") }
    Invoke-FixtureGit $ffmpeg @('add', '--', 'libavcodec')
    Invoke-FixtureGit $ffmpeg @('-c', 'user.name=Release guard test', '-c', 'user.email=guard@example.invalid', 'commit', '-q', '-m', 'source')
    $mirror = Join-Path $fixture 'mpv-ac4-repo'
    New-Item -ItemType Directory -Path $mirror -Force | Out-Null
    Invoke-FixtureGit $mirror @('init', '-q')
    foreach ($dir in @('src','patches','scripts','tests','agent')) { New-Item -ItemType Directory -Path (Join-Path $mirror $dir) -Force | Out-Null }
    foreach ($dir in @('agent','patches','tests','MPV PLAYER AC-4\scripts')) { New-Item -ItemType Directory -Path (Join-Path $fixture $dir) -Force | Out-Null }
    foreach ($name in $names) { Copy-Item -LiteralPath (Join-Path $codecDir $name) -Destination (Join-Path $mirror "src\$name") }
    $diff = @(& git -c "safe.directory=$ffmpeg" -C $ffmpeg diff --no-ext-diff n9.0.2 -- libavcodec/nvjpeg2kdec.c libavcodec/nvjpeg2k_loader.h libavutil/hwcontext_cuda.c libavutil/hwcontext_cuda.h)
    $header = @(& git -c "safe.directory=$ffmpeg" -C $ffmpeg diff --no-index -- /dev/null libavcodec/nvjpeg2k_pack.h)
    if ($LASTEXITCODE -ne 1) { throw 'Fixture header diff failed' }
    $patch = (($diff + $header | ForEach-Object { ($_ -replace "`r$", '') -replace '[ \t]+$', '' }) -join "`n") + "`n"
    [IO.File]::WriteAllText((Join-Path $fixture 'patches\ffmpeg-9.0.2-nvjpeg2k.patch'), $patch)
    foreach ($name in @('ffmpeg-9.0.2-ac4.patch','ffmpeg-9.0.2-libdav2d.patch',
        'mpv-0.42.0-libvvdec-priority.patch','mpv-0.42.0-dav1d-priority.patch',
        'mpv-0.42.0-nvjpeg2k-zero-copy.patch',
        'mpv-0.42.0-nvapi-power-profile.patch','mpv-0.42.0-av2.patch',
        'mpv-0.42.0-cuda-d3d11-interop.patch')) {
        [IO.File]::WriteAllText((Join-Path $fixture "patches\$name"), "fixture`n")
    }
    Get-ChildItem -LiteralPath (Join-Path $fixture 'patches') -File | Copy-Item -Destination (Join-Path $mirror 'patches')
    [IO.File]::WriteAllText((Join-Path $fixture 'tests\test_t27_mpvs_patch_chain.ps1'), "exit 0`n")
    Copy-Item -LiteralPath (Join-Path $fixture 'tests\test_t27_mpvs_patch_chain.ps1') -Destination (Join-Path $mirror 'tests\test_t27_mpvs_patch_chain.ps1')
    [IO.File]::WriteAllText((Join-Path $fixture 'tests\test_t67_ffmpeg_patch_chain.ps1'), "param([string]`$ProjectRoot) exit 0`n")
    Copy-Item -LiteralPath (Join-Path $fixture 'tests\test_t67_ffmpeg_patch_chain.ps1') -Destination (Join-Path $mirror 'tests\test_t67_ffmpeg_patch_chain.ps1')
    [IO.File]::WriteAllText((Join-Path $fixture 'tests\test_t74_patch_separation.ps1'), "exit 0`n")
    Copy-Item -LiteralPath (Join-Path $fixture 'tests\test_t74_patch_separation.ps1') -Destination (Join-Path $mirror 'tests\test_t74_patch_separation.ps1')
    [IO.File]::WriteAllText((Join-Path $fixture 'GEMINI.md'), "fixture`n")
    Copy-Item -LiteralPath (Join-Path $fixture 'GEMINI.md') -Destination (Join-Path $mirror 'GEMINI.md')
    [IO.File]::WriteAllText((Join-Path $fixture 'MPV PLAYER AC-4\scripts\jpeg2000_autotune.lua'), "fixture`n")
    Copy-Item -LiteralPath (Join-Path $fixture 'MPV PLAYER AC-4\scripts\jpeg2000_autotune.lua') -Destination (Join-Path $mirror 'scripts\jpeg2000_autotune.lua')
    Invoke-FixtureGit $mirror @('add', '--all')
    Invoke-FixtureGit $mirror @('-c', 'user.name=Release guard test', '-c', 'user.email=guard@example.invalid', 'commit', '-q', '-m', 'snapshot')
    Check 'matching snapshot accepted' $true '' 'Snapshot'
    [IO.File]::WriteAllText((Join-Path $mirror 'src\nvjpeg2kdec.c'), "stale`n")
    Check 'stale source snapshot blocked' $false 'differs from mirror' 'Snapshot'
    Copy-Item -LiteralPath (Join-Path $codecDir 'nvjpeg2kdec.c') -Destination (Join-Path $mirror 'src\nvjpeg2kdec.c') -Force
    [IO.File]::AppendAllText((Join-Path $fixture 'patches\ffmpeg-9.0.2-nvjpeg2k.patch'), "stale`n")
    Check 'patch mismatch blocked' $false 'differs from mirror' 'Snapshot'
    Copy-Item -LiteralPath (Join-Path $mirror 'patches\ffmpeg-9.0.2-nvjpeg2k.patch') -Destination (Join-Path $fixture 'patches\ffmpeg-9.0.2-nvjpeg2k.patch') -Force
    [IO.File]::WriteAllText((Join-Path $mirror 'untracked.txt'), "new`n")
    Check 'dirty mirror allowed during preparation' $true '' 'Snapshot'
    Check 'dirty mirror blocked at publication' $false 'Release mirror has uncommitted changes' 'Publish'
    Remove-Item -LiteralPath (Join-Path $mirror 'untracked.txt') -Force
    [IO.File]::WriteAllText((Join-Path $mirror 'src\extra.c'), "stray`n")
    Check 'extra mirror src file blocked' $false 'unexpected file' 'Snapshot'
    Remove-Item -LiteralPath (Join-Path $mirror 'src\extra.c') -Force
    [IO.File]::WriteAllText((Join-Path $fixture 'patches\extra.patch'), "stray`n")
    Check 'extra root patch blocked' $false 'unexpected patch file' 'Snapshot'
    Remove-Item -LiteralPath (Join-Path $fixture 'patches\extra.patch') -Force
    [IO.File]::WriteAllText((Join-Path $fixture 'tests\extra_test.lua'), "-- unsynced\n")
    Check 'unsynced lua test blocked' $false 'Required release input is missing' 'Snapshot'
    Remove-Item -LiteralPath (Join-Path $fixture 'tests\extra_test.lua') -Force
    Check 'clean matching publication accepted' $true '' 'Publish'
} finally {
    if (Test-Path -LiteralPath $fixture -PathType Container) {
        $resolvedFixture = (Resolve-Path -LiteralPath $fixture).ProviderPath
        $resolvedTemp = (Resolve-Path -LiteralPath $tempRoot).ProviderPath
        if ([IO.Path]::GetDirectoryName($resolvedFixture) -eq $resolvedTemp) {
            Remove-Item -LiteralPath $resolvedFixture -Recurse -Force
        }
    }
}
Write-Host 'PASS: release source guard rejects dirty or missing source repositories'
