#!/usr/bin/env bash
# Pack synthetic files with the real ext2 and ISO tools. No cross-build needed.
set -euo pipefail
packer="$(cd "$(dirname "$0")" && pwd)/pack-arm64-image.sh"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
export REPO="$PWD" AEGIS="$PWD/aegis" ROOTFS_SIZE=16M LC_ALL=C
mkdir -p aegis/{build/arm64/isodir/boot,tools/limine} stage/{bin,etc/aegis,etc/vigil/services/getty}
echo kernel > aegis/build/arm64/isodir/boot/aegis.elf
echo efi > aegis/tools/limine/BOOTAA64.EFI
echo boot > aegis/tools/limine/limine-uefi-cd.bin
truncate -s 1M aegis/tools/limine/limine-uefi-cd.bin
echo text > stage/etc/vigil/services/getty/mode
echo admin > stage/etc/aegis/admin
cp stage/etc/vigil/services/getty/mode text-mode
cp stage/etc/aegis/admin admin
printf 'payload\0data\n' > payload
cp payload "stage/bin/a file"
chmod 0777 stage/bin
mkdir -p stage/etc/aegis/caps.d
printf 'firstboot AUTH INSTALL\n' > stage/etc/aegis/caps.d/configure
for missing in program policy; do
    if [[ $missing == policy ]]; then
        cp payload stage/bin/configure
        chmod 0755 stage/bin/configure
        mv stage/etc/aegis/caps.d/configure setup-policy
    fi
    if bash "$packer" server stage incomplete.iso >out 2>&1; then
        echo "accepted missing setup $missing" >&2
        exit 1
    fi
    grep -q 'missing first-boot configurator or policy' out
    test ! -e incomplete.iso
done
mv setup-policy stage/etc/aegis/caps.d/configure
for profile in server desktop; do
    if [[ "$profile" == server ]]; then
        mode=text
    else
        mode=graphical
        mkdir stage/apps
        ln -s '/bin/a file' stage/apps/link
    fi
    bash "$packer" "$profile" stage "$profile.iso"
    image="$profile.ext2"
    xorriso -osirrox on -indev "$profile.iso" -extract /boot/rootfs.img "$image" \
        -extract /boot/aegis.elf "$profile.elf" \
        -extract /boot/limine/limine.conf "$profile.conf" \
        -extract /boot/limine/limine-uefi-cd.bin "$profile.bin" \
        -extract /EFI/BOOT/BOOTAA64.EFI "$profile.efi" \
        -report_el_torito plain > catalog 2>iso.log
    grep -Eq '^El Torito boot img +: +1 +UEFI +y ' catalog
    grep -Eq '^El Torito img path +: +1 +/boot/limine/limine-uefi-cd\.bin$' catalog
    cmp "$image" "build/arm64-$profile/rootfs.ext2"
    cmp "$profile.elf" aegis/build/arm64/isodir/boot/aegis.elf
    cmp "$profile.bin" aegis/tools/limine/limine-uefi-cd.bin
    cmp "$profile.efi" aegis/tools/limine/BOOTAA64.EFI
    awk '$1 ~ /^(protocol|path|module_path|cmdline):$/ { $1=$1; print }' "$profile.conf" > boot
    diff -u - boot <<EXPECTED
protocol: limine
path: boot():/boot/aegis.elf
module_path: boot():/boot/rootfs.img
cmdline: boot=$mode aegis_live=1
EXPECTED
    if [[ "$profile" == server ]]; then
        test "$(wc -c < "$image")" -eq 67108864
        # debugfs can return success and no entries for a missing directory.
        debugfs -R 'ls -p /etc/vigil/services/getty' "$image" 2>/dev/null > getty
        grep -q '/\./' getty || { echo 'missing server getty directory' >&2; exit 1; }
        if grep -q /mode/ getty; then exit 1; fi
    else
        test "$(wc -c < "$image")" -lt 16777216
        chmod u+w "$image"
        truncate -s "$ROOTFS_SIZE" "$image"
        debugfs -R 'cat /etc/vigil/services/getty/mode' "$image" 2>/dev/null | cmp - text-mode
        debugfs -R 'ls -p /apps' "$image" 2>/dev/null | grep -Eq '/120[0-7]{3}/0/0/link/'
        debugfs -R 'stat /apps/link' "$image" 2>/dev/null | grep -Fxq 'Fast link dest: "/bin/a file"'
    fi
    e2fsck -fn "$image" >/dev/null
    debugfs -R 'ls -p /' "$image" 2>/dev/null > entries
    for dir in bin sbin apps; do grep -q "/040755/0/0/$dir/" entries; done
    debugfs -R 'ls -p /etc/aegis' "$image" 2>/dev/null | grep -q '/100600/0/0/admin/'
    debugfs -R 'cat /etc/aegis/admin' "$image" 2>/dev/null | cmp - admin
    debugfs -R 'ls -p /bin' "$image" 2>/dev/null | grep -q '/0/0/a file/'
    debugfs -R 'cat "/bin/a file"' "$image" 2>/dev/null | cmp - payload
done

# A failed batch or a replaced granting directory must preserve the old image.
cp server.iso original.iso
printf '#!/bin/sh\necho "set_inode_field: fixture error" >&2\n' > fake-debugfs
chmod +x fake-debugfs
if DEBUGFS=./fake-debugfs bash "$packer" server stage server.iso >log 2>&1; then exit 1; fi
grep -q 'fixture error' log
cmp server.ext2 build/arm64-server/rootfs.ext2
cmp server.iso original.iso
ln -s bin stage/sbin
if bash "$packer" server stage server.iso >log 2>&1; then exit 1; fi
grep -q 'real directory' log
cmp server.ext2 build/arm64-server/rootfs.ext2
cmp server.iso original.iso
echo 'ARM64 images: PASS'
