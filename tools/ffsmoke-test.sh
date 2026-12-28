#!/usr/bin/env bash
# LoricaOS FFmpeg-port smoke test.
#
# Proves the ported static FFmpeg libs (tools/build-ffmpeg.sh) work ON AEGIS.
# Stages a real H.264+AAC mp4 into the rootfs and boots the ffsmoke ISO
# (kernel cmdline `ffsmoke` → vigil runs /bin/ffsmoke) WITH an emulated HDA
# device, so one boot exercises both stages:
#   video: demux + threaded H.264 decode + swscale       → "[FFSMOKE] PASS"
#   audio: decode AAC + swresample → /dev/audio + the A/V clock (syscall 505)
#          → "[FFSMOKE] audio: PASS"
# Run from the repo root. A host FFmpeg with libx264 generates the clip
# unless a nonempty H.264 + AAC fixture is already staged.
set -eu
cd "$(dirname "$0")/.."
source tools/boot-test.sh

MEDIA_DIR="build/ffsmoke-media"
MEDIA="$MEDIA_DIR/clip.mp4"

[ -f build/ffmpeg-install/lib/libavcodec.a ] || bash tools/build-ffmpeg.sh
# Normal ISO builds create a zero-byte placeholder. The 30th frame should
# arrive at decoder drain, and 44.1 kHz silence exercises resampling to 48 kHz.
if [ ! -s "$MEDIA" ]; then
    mkdir -p "$MEDIA_DIR"
    clip=$(mktemp "$MEDIA_DIR/clip.XXXXXXXX")
    if ! ffmpeg -nostdin -v error -f lavfi -i testsrc2=size=160x120:rate=10 \
            -f lavfi -i anullsrc=r=44100:cl=stereo -t 3 -c:v libx264 -bf 2 \
            -c:a aac -f mp4 -y "$clip" || [ ! -s "$clip" ]; then
        rm -f "$clip"
        echo "[ffsmoke-test] FAIL: generating H.264 + AAC clip (requires ffmpeg with libx264)" >&2
        exit 1
    fi
    chmod 0644 "$clip"    # debugfs copies the host file mode into /usr/share
    mv "$clip" "$MEDIA"
fi

make ffsmoke-iso
boot_iso build/loricaos-ffsmoke.iso 150 '\[FFSMOKE\] audio: PASS' \
    '\[FFSMOKE\] .*(FAIL|SKIP)' 5 -smp 4 \
    -audiodev none,id=snd0 -device intel-hda -device hda-duplex,audiodev=snd0
echo "[ffsmoke-test] PASS: H.264 conversion, AAC playback and audio clock on LoricaOS"
LC_ALL=C grep -aF '[FFSMOKE]' "$LOG"
