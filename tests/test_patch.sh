#!/bin/bash
set -euo pipefail
cd /r/mpv-ac4-repo
TMPTEST=$(mktemp -d /r/tmp/patch_test.XXXXX)
trap 'case "$TMPTEST" in /r/tmp/patch_test.*) rm -rf -- "$TMPTEST";; esac' EXIT
git -C /r/src/ffmpeg-upstream archive n9.0.2 | tar -x -C "$TMPTEST"
echo "Applying patch (dry run)..."
patch -p1 -d "$TMPTEST" --batch --forward --dry-run < patches/ffmpeg-9.0.2-nvjpeg2k.patch
echo "FFmpeg nvJPEG2000 patch applies to n9.0.2"
