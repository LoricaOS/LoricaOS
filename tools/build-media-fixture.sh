#!/usr/bin/env bash
# Synthetic files only. Never modify the candidate or the live user's home.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
out=$PWD/build/catalog-test
cp "$out/base.img" "$tmp/media.img"
(
    cd "$tmp"
    # Restore the candidate's logical extent before inserting test data.
    truncate -s 64M media.img
    resize2fs media.img 64M
    ffmpeg -loglevel error -f lavfi -i testsrc2=size=320x180:rate=12:duration=5 \
        -f lavfi -i sine=frequency=330:sample_rate=48000:duration=3 -pix_fmt yuv420p \
        -c:v mpeg4 -q:v 5 -c:a aac -movflags +faststart clip.mp4
    ffmpeg -loglevel error -f lavfi -i sine=frequency=523:duration=3 -ar 44100 -ac 1 -c:a pcm_s16le tone.wav
    ffmpeg -loglevel error -i tone.wav -b:a 128k sample.mp3
    ffmpeg -loglevel error -f lavfi -i smptebars=size=640x360 -frames:v 1 colors.png
    for ext in mp4 wav png; do echo invalid > "bad.$ext"; done
    for file in *.mp4 *.mp3 *.wav *.png; do
        debugfs -w -R "write $file /home/live/$file" media.img
        DEBUGFS_PAGER=cat debugfs -R "dump /home/live/$file /dev/stdout" media.img | cmp "$file" -
    done
    e2fsck -fn media.img
)
mv "$tmp/media.img" "$out/media.img"
