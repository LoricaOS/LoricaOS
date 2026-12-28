#!/usr/bin/env bash
# Turn the staged ARM64 tree into an ext2 ramdisk and a Limine UEFI ISO.
set -euo pipefail
REPO="${REPO:-$(cd "$(dirname "$0")/.." && pwd)}"
AEGIS="${AEGIS:-/root/aegis}"
PROFILE="${1:?expected server or desktop}"
STAGE="${2:?expected rootfs staging directory}"
ISO="${3:?expected ISO path}"
case "$PROFILE" in
    server)  mode=text; size=64M; padding=full ;;
    # The Pi TFTP path needs a small transfer. Aegis restores the zero tail.
    desktop) mode=graphical; size="${ROOTFS_SIZE:-128M}"; padding=trim ;;
    *) echo "Unknown ARM64 profile: $PROFILE" >&2; exit 2 ;;
esac

source "$(dirname "$0")/rootfs-common.sh"
build="$REPO/build/arm64-$PROFILE"
OUT="$build/rootfs.ext2"
mkdir -p "$build"
check_anchor_sources "$STAGE"
if [[ ! -f "$STAGE/etc/aegis/configured" ]] &&
   [[ ! -f "$STAGE/bin/configure" || ! -x "$STAGE/bin/configure" ||
      ! -s "$STAGE/etc/aegis/caps.d/configure" ]]; then
    echo '[rootfs] missing first-boot configurator or policy' >&2
    exit 1
fi
if [[ ! -f "$STAGE/etc/aegis/admin" || -L "$STAGE/etc/aegis/admin" ]]; then
    echo '[rootfs] expected a regular /etc/aegis/admin' >&2
    exit 1
fi
begin_image
"${MKE2FS:-mke2fs}" -q -t ext2 -F -b 4096 -i 32768 -L aegis-arm64 \
    -d "$STAGE" "$ROOTFS_IMG" "$size"

# mke2fs -d preserves host ownership. Apply DAC ownership inside the image,
# including directories and symlinks, without changing the shared staging tree.
find "$STAGE" -mindepth 1 -print0 | while IFS= read -r -d '' entry; do
    path="${entry#"${STAGE%/}"}"
    if [[ "$path" == *\"* || "$path" == *[[:cntrl:]]* ]]; then
        echo "[rootfs] unsupported debugfs path: $path" >&2
        exit 1
    fi
    printf 'set_inode_field "%s" uid 0\nset_inode_field "%s" gid 0\n' "$path" "$path"
done > "$COMMANDS"
for anchor in "${BUILTIN_GRANT_ANCHORS[@]}"; do
    if [[ ! -d "$STAGE$anchor" ]]; then
        printf 'mkdir %s\n' "$anchor"
    fi
    printf 'set_inode_field %s mode 040755\n' "$anchor"
done >> "$COMMANDS"
echo 'set_inode_field /etc/aegis/admin mode 0100600' >> "$COMMANDS"

# Vigil treats an absent mode as unconditional. The Pi server needs a login
# even on boot=graphical. Only its image drops the desktop's text restriction.
getty=/etc/vigil/services/getty/mode
if [[ "$PROFILE" == server ]]; then
    echo "rm $getty" >> "$COMMANDS"
elif [[ "$(cat "$STAGE$getty")" != text ]]; then
    echo '[rootfs] desktop getty must require boot=text' >&2
    exit 1
fi
finish_image "$padding"

isodir="$build/isodir"
rm -rf "$isodir"
mkdir -p "$isodir/boot/limine" "$isodir/EFI/BOOT"
cp "$AEGIS/build/arm64/isodir/boot/aegis.elf" "$isodir/boot/"
cp "$OUT" "$isodir/boot/rootfs.img"
cp "$AEGIS/tools/limine/limine-uefi-cd.bin" "$isodir/boot/limine/"
cp "$AEGIS/tools/limine/BOOTAA64.EFI" "$isodir/EFI/BOOT/"
cat > "$isodir/boot/limine/limine.conf" <<EOF
timeout: 0

/LoricaOS arm64 ($PROFILE)
    protocol: limine
    path: boot():/boot/aegis.elf
    module_path: boot():/boot/rootfs.img
    cmdline: boot=$mode aegis_live=1
EOF
xorriso -as mkisofs -R -r -J --efi-boot boot/limine/limine-uefi-cd.bin \
    -efi-boot-part --efi-boot-image --protective-msdos-label \
    "$isodir" -o "$ISO" >"$build/iso.log" 2>&1 || {
    tail -20 "$build/iso.log" >&2
    exit 1
}
echo "[arm64-$PROFILE] ISO: $ISO"
