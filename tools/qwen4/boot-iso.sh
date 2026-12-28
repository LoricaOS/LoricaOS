#!/bin/sh
# Run from the LoricaOS tree after make compute-iso. Boot the ext2 disk
# directly. Loading a 31 GiB model as a Limine module would duplicate it.
set -eu
kernel=${1:?usage: boot-iso.sh KERNEL OUTPUT.iso}
out=${2:?missing output ISO}
test -s "$kernel" && test ! -e "$out"
limine=tools/limine
dir=$(mktemp -d "${TMPDIR:-/tmp}/lorica-qwen4.XXXXXXXX")
trap 'rm -rf "$dir"' EXIT
mkdir -p "$dir/boot/limine" "$dir/EFI/BOOT"
cp "$kernel" "$dir/boot/aegis.elf"
conf=$dir/boot/limine/limine.conf
if [ -n "${NVIDIA_FW:-}" ]; then
    cp "$NVIDIA_FW" "$dir/boot/nvidia.fw"
    NVIDIA_FW_HASH=$(tools/blake2b.sh "$dir/boot/nvidia.fw")
    export WITH_NVIDIA_FW=1 NVIDIA_FW_HASH
fi
KERNEL_HASH=$(tools/blake2b.sh "$dir/boot/aegis.elf") sh tools/gen-limine-conf.sh qwen4 > "$conf"
grep -q 'cmdline: boot=text qwen4$' "$conf"
if [ -n "${NVIDIA_FW:-}" ]; then
    test "$(grep -c 'module_path:' "$conf")" = 1
    grep -Fq "nvidia.fw#$NVIDIA_FW_HASH" "$conf"
    grep -q 'module_cmdline: aegis-nvidia$' "$conf"
elif grep -q 'module_path:' "$conf"; then exit 1; fi
cp "$limine/limine-bios.sys" "$limine/limine-bios-cd.bin" "$dir/boot/limine/"
tools/prepare-limine-efi.sh "$limine/BOOTX64.EFI" "$conf" "$dir/EFI/BOOT/BOOTX64.EFI"
esp=$dir/boot/limine/uefi-boot.img
mformat -C -i "$esp" -T 2048 -h 16 -s 63 -c 1 ::
mmd -i "$esp" ::EFI ::EFI/BOOT
mcopy -i "$esp" "$dir/EFI/BOOT/BOOTX64.EFI" ::EFI/BOOT/
xorriso -as mkisofs -R -r -J -b boot/limine/limine-bios-cd.bin \
    -no-emul-boot -boot-load-size 4 -boot-info-table \
    --efi-boot boot/limine/uefi-boot.img -efi-boot-part --efi-boot-image \
    --protective-msdos-label "$dir" -o "$out"
build/limine bios-install "$out"
