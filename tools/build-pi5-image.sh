#!/usr/bin/env bash
# Stage a LoricaOS Pi 5 boot partition. No devices, mounts or root needed.
# Usage: bash tools/build-pi5-image.sh [<pi5-kernel.img> <rootfs.ext2> [<new-dir>]]
# With no arguments, use the sibling Aegis checkout (override with AEGIS)
# and the LoricaOS ARM64 desktop image. Both artifacts are also available
# from the loricaos-arm64 CI build. Pass the server rootfs for a text login.
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
case $# in
    0) KERNEL="${AEGIS:-$REPO/../Aegis}/build/pi5native/pi5-kernel.img"
       ROOTFS="$REPO/build/arm64-desktop/rootfs.ext2" ;;
    2|3) KERNEL="$1"; ROOTFS="$2" ;;
    *) echo "usage: $0 [<pi5-kernel.img> <rootfs.ext2> [<new-dir>]]" >&2; exit 2 ;;
esac
for f in "$KERNEL" "$ROOTFS"; do
    if [[ ! -f "$f" || ! -s "$f" ]]; then
        echo "build-pi5-image: missing or empty $f" >&2
        echo "Provide the native Aegis pi5-kernel.img and LoricaOS ARM64 rootfs.ext2." >&2
        exit 1
    fi
done

FW_CACHE="$REPO/references/pi-firmware"
FW_BASE="https://github.com/raspberrypi/firmware/raw/master/boot"
mkdir -p "$FW_CACHE/overlays"
fetch() {
    local dest="$FW_CACHE/$1" tmp
    [[ -s "$dest" ]] && return 0
    tmp="$(mktemp "$dest.XXXXXXXX")" || return 1
    if curl -fsSL -o "$tmp" "$FW_BASE/$1" && [[ -s "$tmp" ]]; then
        mv "$tmp" "$dest"
    else
        rm -f "$tmp"
        return 1
    fi
}
dtb=bcm2712-rpi-5-b.dtb
overlay=overlays/bcm2712d0.dtbo
fetch "$dtb" || { echo "build-pi5-image: could not fetch $dtb" >&2; exit 1; }
fetch "$overlay" || echo "build-pi5-image: optional overlay skipped" >&2

# The disk builder supplies its own fresh directory. For standalone runs,
# keep the previous boot files until the new set is complete.
if [[ $# == 3 ]]; then
    STAGE="$3"
    mkdir "$STAGE"
else
    mkdir -p "$REPO/build"
    STAGE="$(mktemp -d "$REPO/build/.pi5-image.XXXXXXXX")"
    trap 'rm -rf "$STAGE"' EXIT
fi
cp "$FW_CACHE/$dtb" "$STAGE/"
if [[ -s "$FW_CACHE/$overlay" ]]; then
    mkdir "$STAGE/overlays"
    cp "$FW_CACHE/$overlay" "$STAGE/overlays/"
fi
cp "$KERNEL" "$STAGE/kernel_2712.img"
cp "$ROOTFS" "$STAGE/rootfs.ext2"

# Match Aegis Makefile.pi5native's kernel load address and firmware options.
# The firmware passes the ext2 ramdisk location to Aegis in the device tree.
cat > "$STAGE/config.txt" <<'CFG'
kernel=kernel_2712.img
kernel_address=0x80000
initramfs rootfs.ext2 followkernel
enable_uart=1
os_check=0
pciex4_reset=0
usb_max_current_enable=1
dtparam=pciex1
CFG

if [[ $# != 3 ]]; then
    OUT_DIR="$REPO/build/pi5-image"
    rm -rf "$OUT_DIR"
    mv "$STAGE" "$OUT_DIR"
    cat <<EOF
LoricaOS Pi 5 boot files ready in $OUT_DIR
Copy the contents, including overlays/ if present, to the root of a FAT32
boot partition. Eject the card cleanly before inserting it into the Pi 5.
For boot logs, use the 3-pin UART debug header between the two micro-HDMI
ports at 115200 8N1. Hardware boot remains unverified.
EOF
fi
