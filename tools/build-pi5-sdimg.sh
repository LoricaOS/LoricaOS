#!/usr/bin/env bash
# Pack the same boot files as build-pi5-image.sh into a single MBR/FAT32
# Raspberry Pi 5 image. Requires mtools and truncate. No mounts or root.
# Usage: bash tools/build-pi5-sdimg.sh <pi5-kernel.img> <rootfs.ext2> <out.img>
# Hardware boot remains unverified.
set -euo pipefail
if [[ $# != 3 ]]; then
    echo "usage: $0 <pi5-kernel.img> <rootfs.ext2> <out.img>" >&2
    exit 2
fi
OUT="$3"
if [[ -d "$OUT" || "$OUT" -ef "$1" || "$OUT" -ef "$2" ]]; then
    echo "build-pi5-sdimg: expected a separate output image" >&2
    exit 1
fi

# Build beside the destination so a failed copy cannot truncate a good image.
WORK="$(mktemp -d "$(dirname "$OUT")/.pi5-sdimg.XXXXXXXX")"
trap 'rm -rf "$WORK"' EXIT
bash "$(dirname "$0")/build-pi5-image.sh" "$1" "$2" "$WORK/stage"

# FAT stores the entire sparse ext2 file. Count logical bytes, round up to
# MiB and add 32 MiB of slack, with a 64 MiB minimum for FAT32.
bytes=$(find "$WORK/stage" -type f -exec wc -c {} \; | awk '{s += $1} END {printf "%.0f", s}')
FAT_MB=$(( (bytes + 1048575) / 1048576 + 32 ))
if (( FAT_MB < 64 )); then FAT_MB=64; fi

# One cylinder (64 heads x 32 sectors) is 1 MiB. Leave the first one
# for the MBR and record the same start LBA in the FAT boot sector.
(
    cd "$WORK"
    truncate -s "$((FAT_MB + 1))M" disk.img
    part='disk.img|partition=1'
    mpartition -i "$part" -I -c -h 64 -s 32 -b 2048 -l "$((FAT_MB * 2048))" -T 12 ::
    mformat -i "$part" -F -h 64 -n 32 -H 2048 -v LORICA ::
    mcopy -i "$part" -s stage/* ::/
)
mv -f "$WORK/disk.img" "$OUT"
echo "[pi5-sdimg] -> $OUT ($(( FAT_MB + 1 )) MiB, FAT32 $FAT_MB MiB)"
