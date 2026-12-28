#!/bin/sh
# Offline host check. Needs the FFmpeg development libraries and a CLI with libx264.
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d "${TMPDIR:-/tmp}/ffsmoke.XXXXXX")
trap 'rm -rf "$out"' EXIT HUP INT TERM
prefix=${FFMPEG_PREFIX:-$(dirname "$(dirname "$(command -v ffmpeg)")")}
${CC:-cc} -O2 -Wall -Wextra -Werror -I"$prefix/include" -L"$prefix/lib" \
    tools/ffsmoke-test.c -o "$out/test" -lavformat -lavcodec -lswscale -lswresample -lavutil

for n in 1 29 30 31 60; do
    ffmpeg -v error -f lavfi -i testsrc2=size=160x96:rate=30 -frames:v "$n" \
        -c:v libx264 -bf 2 -an "$out/$n.mp4"
    # Compare the selected frame with the CLI, including frames held until EOF.
    idx=$(( (n < 30 ? n : 30) - 1 ))
    ffmpeg -v error -i "$out/$n.mp4" -sws_flags bilinear -vf "select=eq(n\,$idx)" \
        -frames:v 1 -f rawvideo -pix_fmt bgra "$out/$n.bgra"
    sum=$(python3 -c 'import sys; print(sum(sys.stdin.buffer.read()))' < "$out/$n.bgra")
    "$out/test" "$out/$n.mp4" > "$out/log" 2>&1
    grep -F "frames=$n rgbsum=$sum " "$out/log"
done

ffmpeg -v error -f lavfi -i anullsrc=r=44100:cl=stereo -t 1 -c:a pcm_s16le "$out/audio.mkv"
"$out/test" -audio "$out/audio.mkv" > "$out/log" 2>&1
grep -E 'fed_ms=1000 clock_mid=[1-9][0-9]* clock_final=1000$' "$out/log"
# Legacy HDA may report a small amount of silence at the end of the ring.
for tail in 11 20; do
    TAIL_MS=$tail "$out/test" -audio "$out/audio.mkv" > "$out/log" 2>&1
    grep -F "clock_final=$((1000 + tail))" "$out/log"
done
for tail in -1 -100 21; do
    if TAIL_MS=$tail "$out/test" -audio "$out/audio.mkv" > "$out/log" 2>&1; then exit 1; fi
    grep -F 'audio: FAIL' "$out/log"
done
if STALL=1 "$out/test" -audio "$out/audio.mkv" > "$out/log" 2>&1; then exit 1; fi
grep -F 'audio: FAIL clock lagged' "$out/log"
if FAIL_WRITE=1 "$out/test" -audio "$out/audio.mkv" > "$out/log" 2>&1; then exit 1; fi
grep -F 'audio: FAIL write' "$out/log"
echo "ffsmoke: host decode, resample, drain and audio failure checks passed"
