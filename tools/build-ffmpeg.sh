#!/bin/bash
# tools/build-ffmpeg.sh — configure and compile trimmed static FFmpeg decode
# libs for the lumen-video player: libavformat + libavcodec + libswscale +
# libswresample + libavutil, nothing else (no programs, no encoders, no
# network, no filters, no devices).
#
# Cross-parametrizable like build-curl.sh: set CC/ARCH/STRIP/SUFFIX for arm64
# (CC=<aarch64 musl gcc> ARCH=aarch64 SUFFIX=-arm64). x86 asm needs nasm.
# Install lands in build/ffmpeg-install${SUFFIX}/{lib,include}.
set -euo pipefail
source "$(dirname "$0")/build-env.sh"

REPO="${REPO:-$(git rev-parse --show-toplevel)}"
CC="${CC:-musl-gcc}"
ARCH="${ARCH:-x86_64}"
SUFFIX="${SUFFIX:-}"
FFMPEG_SRC="$REPO/references/ffmpeg"
BUILD_DIR="$REPO/build/ffmpeg-build${SUFFIX}"
OUT="$REPO/build/ffmpeg-install${SUFFIX}"

[ -f "$FFMPEG_SRC/configure" ] || bash "$REPO/tools/fetch-ffmpeg.sh"

mkdir -p "$BUILD_DIR"
cd "$BUILD_DIR"

cross=()
if [[ -n ${CROSS_PREFIX:-} ]]; then
    cross+=(--enable-cross-compile "--cross-prefix=$CROSS_PREFIX")
fi

# --disable-everything + explicit enables keeps the closure auditable: only
# decode paths a video player needs. Codecs: h264/hevc/vp9/mpeg4/mpeg2 video;
# aac/mp3/ac3/opus/vorbis/flac/pcm audio (opus+vorbis so webm/mkv audio works).
# Demuxers: mov(=mp4/m4a)/matroska(=mkv+webm)/avi/mpegts. file protocol only.
"$FFMPEG_SRC/configure" \
  "${cross[@]}" \
  --cc="$CC" \
  --arch="$ARCH" \
  --target-os=linux \
  --prefix="$OUT" \
  --enable-small --extra-cflags="-ffunction-sections -fdata-sections -fno-pie" \
  --extra-ldflags="-static -no-pie" \
  --pkg-config=false \
  --enable-static --disable-shared \
  --disable-everything \
  --disable-autodetect \
  --disable-programs \
  --disable-doc \
  --disable-network \
  --disable-avdevice \
  --disable-avfilter \
  --disable-postproc \
  --disable-encoders \
  --disable-muxers \
  --disable-bsfs \
  --disable-debug \
  --enable-swscale \
  --enable-swresample \
  --enable-decoder=h264,hevc,vp9,mpeg4,mpeg2video,aac,mp3,ac3,opus,vorbis,flac,pcm_s16le \
  --enable-parser=h264,hevc,vp9,mpegvideo,mpeg4video,aac,mpegaudio,ac3,opus,vorbis,flac \
  --enable-demuxer=mov,matroska,avi,mpegts \
  --enable-protocol=file

# Each static library embeds the configure command in version.o. Remap
# only its diagnostic string, leaving real compiler and install paths intact.
python3 - "$REPO" <<'PYCONFIG'
from pathlib import Path
import sys
header = Path("config.h")
lines = header.read_text().splitlines(keepends=True)
header.write_text("".join(
    line.replace(sys.argv[1] + "/", "/usr/src/loricaos/")
    if line.startswith("#define FFMPEG_CONFIGURATION ") else line
    for line in lines))
PYCONFIG

make -j"${JOBS:-$(nproc)}"
make install >/dev/null

echo "[ffmpeg] installed: $OUT"
ls -l "$OUT/lib"
