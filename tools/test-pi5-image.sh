#!/usr/bin/env bash
# Build both Pi 5 outputs offline with synthetic inputs and real FAT tools.
set -euo pipefail
tools="$(cd "$(dirname "$0")" && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
mkdir -p tools bin build/arm64-desktop references/pi-firmware/overlays
cp "$tools"/build-pi5-{image,sdimg}.sh tools/
export PATH="$PWD/bin:$PATH" AEGIS="$PWD/kernel checkout"
printf '#!/bin/sh\nexit 1\n' > bin/curl
chmod +x bin/curl
kernel="$AEGIS/build/pi5native/pi5-kernel.img"
rootfs=build/arm64-desktop/rootfs.ext2
firmware=references/pi-firmware
mkdir -p "$(dirname "$kernel")"
printf 'pi5\0kernel' > "$kernel"
echo dtb > "$firmware/bcm2712-rpi-5-b.dtb"
echo overlay > "$firmware/overlays/bcm2712d0.dtbo"
# Sparse files still need their full length on FAT.
truncate -s 64M "$rootfs"
printf 'end\n' >> "$rootfs"
bash tools/build-pi5-image.sh
stage=build/pi5-image
cmp "$kernel" "$stage/kernel_2712.img"
cmp "$rootfs" "$stage/rootfs.ext2"
cmp "$firmware/bcm2712-rpi-5-b.dtb" "$stage/bcm2712-rpi-5-b.dtb"
cmp "$firmware/overlays/bcm2712d0.dtbo" "$stage/overlays/bcm2712d0.dtbo"
grep -Fxq kernel=kernel_2712.img "$stage/config.txt"
grep -Fxq kernel_address=0x80000 "$stage/config.txt"
grep -Fxq 'initramfs rootfs.ext2 followkernel' "$stage/config.txt"

disk='build/Pi 5.img'
bash tools/build-pi5-sdimg.sh "$kernel" "$rootfs" "$disk"
python3 - "$disk" <<'PY'
import os, struct, sys
with open(sys.argv[1], 'rb') as f:
    mbr = f.read(512)
    assert mbr[510:] == b'\x55\xaa'
    assert mbr[450] == 0x0c and not any(mbr[462:510])
    start, length = struct.unpack_from('<II', mbr, 454)
    assert start == 2048 and (start + length) * 512 == os.fstat(f.fileno()).st_size
    f.seek(start * 512)
    boot = f.read(512)
    assert boot[82:90] == b'FAT32   '
    assert struct.unpack_from('<II', boot, 28) == (start, length)
PY
mkdir readback
mcopy -i "$disk@@1048576" -s '::*' readback/
diff -r "$stage" readback

# Rebuilding offline without the optional overlay must drop an old copy.
mv "$firmware/overlays/bcm2712d0.dtbo" overlay
bash tools/build-pi5-image.sh "$kernel" "$rootfs"
test ! -e "$stage/overlays/bcm2712d0.dtbo"
cmp "$rootfs" "$stage/rootfs.ext2"
: > empty.ext2
if bash tools/build-pi5-image.sh "$kernel" empty.ext2; then exit 1; fi
cmp "$rootfs" "$stage/rootfs.ext2"
# Publication waits for the last FAT write, even when replacing a prior image.
echo previous > "$disk"
printf '#!/bin/sh\necho "copy failed" >&2\nexit 1\n' > bin/mcopy
chmod +x bin/mcopy
if bash tools/build-pi5-sdimg.sh "$kernel" "$rootfs" "$disk" 2>log; then exit 1; fi
grep -Fxq 'copy failed' log
grep -Fxq previous "$disk"
echo 'Pi 5 boot files and SD image: PASS'
