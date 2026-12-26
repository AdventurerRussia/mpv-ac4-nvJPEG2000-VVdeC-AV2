$ErrorActionPreference = "Stop"

Write-Host "=== Auto-generating ffmpeg-9.0.2-nvjpeg2k.patch ===" -ForegroundColor Cyan

$REPO_PATCH = "R:\mpv-ac4-repo\patches\ffmpeg-9.0.2-nvjpeg2k.patch"
$LOCAL_PATCH = "R:\patches\ffmpeg-9.0.2-nvjpeg2k.patch"

# Use git diff from ffmpeg-upstream against initial upstream state
$cmd = "cd /r/src/ffmpeg-upstream && git diff n9.0.2 -- libavcodec/nvjpeg2kdec.c libavcodec/nvjpeg2k_loader.h libavutil/hwcontext_cuda.c libavutil/hwcontext_cuda.h"
$patchContent = & powershell -ExecutionPolicy Bypass -File "R:\agent\msys.ps1" $cmd
$patchDiffExit = $LASTEXITCODE
if ($patchDiffExit -ne 0) {
    throw "Could not generate the FFmpeg patch diff (exit $patchDiffExit)."
}
if (-not $patchContent) {
    throw 'The FFmpeg patch diff is empty; refusing to overwrite the synchronized patch.'
}

# The active FFmpeg source also contains AC4, VVdeC, dav2d and AV2 changes in
# libavcodec/Makefile. Those hunks belong to their own patches in the release
# chain. Keep only the nvJPEG2000 object registration here so regenerating this
# patch cannot duplicate or drop another component's Makefile changes.
$makefileDiff = @(
    'diff --git a/libavcodec/Makefile b/libavcodec/Makefile',
    '--- a/libavcodec/Makefile',
    '+++ b/libavcodec/Makefile',
    '@@ -513,2 +513,3 @@',
    '                                           jpeg2000dwt.o mqcdec.o mqc.o jpeg2000htdec.o',
    '+OBJS-$(CONFIG_JPEG2000_NVJPEG_DECODER) += nvjpeg2kdec.o',
    ' OBJS-$(CONFIG_JPEGLS_DECODER)          += jpeglsdec.o jpegls.o'
)
$allcodecsDiff = @(
    'diff --git a/libavcodec/allcodecs.c b/libavcodec/allcodecs.c',
    '--- a/libavcodec/allcodecs.c',
    '+++ b/libavcodec/allcodecs.c',
    '@@ -181,2 +181,3 @@',
    ' extern const FFCodec ff_jpeg2000_encoder;',
    '+extern const FFCodec ff_jpeg2000_nvjpeg_decoder;',
    ' extern const FFCodec ff_jpeg2000_decoder;'
)
$patchContent = @($makefileDiff) + @('') + @($allcodecsDiff) + @('') + @($patchContent)

# nvjpeg2k_pack.h is new relative to the n9.0.2 base. Emit it separately so the
# patch stays stable whether the working copy tracks the file or not, and keep
# this new-file section at the end of the generated patch.
$headerDiffCmd = "cd /r/src/ffmpeg-upstream && git diff --no-index -- /dev/null libavcodec/nvjpeg2k_pack.h"
$headerDiff = & powershell -ExecutionPolicy Bypass -File "R:\agent\msys.ps1" $headerDiffCmd
$headerDiffExit = $LASTEXITCODE
if ($headerDiffExit -eq 1 -and $headerDiff) {
    $patchContent = @($patchContent) + @($headerDiff)
} elseif ($headerDiffExit -ne 0) {
    throw "Could not generate the standalone nvjpeg2k_pack.h patch (exit $headerDiffExit)."
}

if ($patchContent) {
    # The MSYS wrapper may return CRLF-terminated strings even when the
    # generated patch is intended to be LF-only.  Normalize the diff lines
    # before persisting it so git diff --check is deterministic on Windows.
    $patchContent = @($patchContent | ForEach-Object {
        ($_ -replace "`r$", "") -replace "[ \t]+$", ""
    })

    $packHeaderDiff = 'diff --git a/libavcodec/nvjpeg2k_pack.h b/libavcodec/nvjpeg2k_pack.h'
    $packHeaderDiffCount = @($patchContent | Where-Object { $_ -ceq $packHeaderDiff }).Count
    if ($packHeaderDiffCount -ne 1) {
        throw "Expected exactly one nvjpeg2k_pack.h section in the generated patch; found $packHeaderDiffCount."
    }

    # Keep the release mirror's source snapshots synchronized with FFmpeg.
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
