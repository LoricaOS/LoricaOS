#!/bin/bash
# tools/fetch-ffmpeg.sh — fetch the FFmpeg source tarball into references/ffmpeg/.
# FFmpeg is built as trimmed static decode libs by tools/build-ffmpeg.sh for the
# lumen-video player (libavformat/avcodec/swscale/swresample/avutil only).
set -e
REPO="${REPO:-$(git rev-parse --show-toplevel)}"
VER="${FFMPEG_VERSION:-6.1.2}"
URL="https://ffmpeg.org/releases/ffmpeg-${VER}.tar.xz"

if [ -f "$REPO/references/ffmpeg/configure" ]; then
    echo "[ffmpeg] source already present at references/ffmpeg/ — skip"
    exit 0
fi

TMP=$(mktemp)
trap 'rm -f "$TMP"' EXIT
curl -fL --retry 2 --connect-timeout 20 --max-time 600 -o "$TMP" "$URL"
if [[ $VER == 6.1.2 ]]; then
    echo "3b624649725ecdc565c903ca6643d41f33bd49239922e45c9b1442c63dca4e38  $TMP" | sha256sum -c -
fi
mkdir -p "$REPO/references"
cd "$REPO/references"
tar xJf "$TMP"
rm -rf ffmpeg
mv "ffmpeg-${VER}" ffmpeg
echo "[ffmpeg] source extracted to references/ffmpeg/ (${VER})"
