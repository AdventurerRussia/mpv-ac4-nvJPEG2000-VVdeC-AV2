$ErrorActionPreference = "Stop"

Write-Host "=== Auto-generating ffmpeg-9.0.2-nvjpeg2k.patch ===" -ForegroundColor Cyan

$REPO_PATCH = "R:\mpv-ac4-repo\patches\ffmpeg-9.0.2-nvjpeg2k.patch"
$LOCAL_PATCH = "R:\patches\ffmpeg-9.0.2-nvjpeg2k.patch"

# Use git diff from ffmpeg-upstream against initial upstream state
$cmd = "cd /r/src/ffmpeg-upstream && git diff n9.0.2 -- libavcodec/nvjpeg2kdec.c libavcodec/nvjpeg2k_loader.h libavutil/hwcontext_cuda.c libavutil/hwcontext_cuda.h"
$patchContent = & powershell -ExecutionPolicy Bypass -File "R:\agent\msys.ps1" $cmd

# nvjpeg2k_pack.h is a new internal header and is intentionally not staged in
# the working tree.  Add its standalone /dev/null diff to the generated patch
# without changing the user's index state.
$headerDiffCmd = "cd /r/src/ffmpeg-upstream && git diff --no-index -- /dev/null libavcodec/nvjpeg2k_pack.h"
$headerDiff = & powershell -ExecutionPolicy Bypass -File "R:\agent\msys.ps1" $headerDiffCmd
if ($LASTEXITCODE -eq 1 -and $headerDiff) {
    $patchContent = @($patchContent) + @($headerDiff)
}

if ($patchContent) {
    # The MSYS wrapper may return CRLF-terminated strings even when the
    # generated patch is intended to be LF-only.  Normalize the diff lines
    # before persisting it so git diff --check is deterministic on Windows.
    $patchContent = @($patchContent | ForEach-Object {
        ($_ -replace "`r$", "") -replace "[ \t]+$", ""
    })

    # If nvjpeg files are untracked in git upstream, create diff manually
    $srcDec = "R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c"
    $srcLoader = "R:\src\ffmpeg-upstream\libavcodec\nvjpeg2k_loader.h"
    $srcPack = "R:\src\ffmpeg-upstream\libavcodec\nvjpeg2k_pack.h"
    
    Copy-Item $srcDec "R:\mpv-ac4-repo\src\nvjpeg2kdec.c" -Force
    Copy-Item $srcLoader "R:\mpv-ac4-repo\src\nvjpeg2k_loader.h" -Force
    Copy-Item $srcPack "R:\mpv-ac4-repo\src\nvjpeg2k_pack.h" -Force
    
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    # Keep mirror source files LF-only.  Do not rewrite the FFmpeg working
    # copy: it may have user-owned line-ending state outside this release
    # mirror.
    foreach ($mirrorSource in @(
        "R:\mpv-ac4-repo\src\nvjpeg2kdec.c",
        "R:\mpv-ac4-repo\src\nvjpeg2k_loader.h",
        "R:\mpv-ac4-repo\src\nvjpeg2k_pack.h"
    )) {
        $mirrorText = [System.IO.File]::ReadAllText($mirrorSource)
        $mirrorText = $mirrorText -replace "`r`n", "`n" -replace "`r", "`n"
        [System.IO.File]::WriteAllText($mirrorSource, $mirrorText, $utf8NoBom)
    }

    # Persist the generated unified diff in both patch locations.
    [System.IO.File]::WriteAllText($LOCAL_PATCH, (($patchContent -join "`n") + "`n"), $utf8NoBom)
    Copy-Item $LOCAL_PATCH $REPO_PATCH -Force
    
    Write-Host "  Updated src/ and synchronized the standalone patch." -ForegroundColor Green
}
else {
    Write-Host "  Warning: could not generate git diff directly." -ForegroundColor Yellow
}
