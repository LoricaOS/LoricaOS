#!/usr/bin/env bash
# Offline assembly test. Use the cached Limine release and small local payloads
# in place of the kernel, firmware, userland, and desktop package downloads.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
[[ -s tools/limine/limine.c ]] || { echo "expected a cached Limine release" >&2; exit 1; }
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1700000000} STRIP_TOOL=false

assemble() (
    local dir=$1
    mkdir -p "$dir/tools"
    cp Makefile VERSION KERNEL_VERSION "$dir/"
    cp -R rootfs rootfs-desktop assets "$dir/"
    cp -R tools/limine "$dir/tools/"
    cp tools/{rootfs-common,build-rootfs,assemble-desktop-rootfs,stage-desktop-fonts,build-recovery-rootfs}.sh \
        tools/{blake2b,gen-limine-conf,prepare-limine-efi}.sh "$dir/tools/"
    cd "$dir"
    mkdir -p build/desktop-overlay/bin user/bin/{gui-installer,lorica-recover} vendor
    printf 'payload /lib/ld-musl-x86_64.so.1\npayload /bin/vigil\n' > rootfs.manifest
    printf 'loricaos-release\t1\t\tbuilt-in\ndesktop\t1\t\tbuilt-in\n' > build/desktop-overlay.db
    for file in payload build/aegis-stripped.elf build/desktop-overlay/bin/{bastion,lumen} \
            user/bin/gui-installer/gui-installer.elf user/bin/lorica-recover/lorica-recover.elf \
            vendor/iwlwifi-cc-a0-59.ucode; do
        echo "$file" > "$file"
    done
    "${MAKE:-make}" -s -j2 -o tools/limine/.fetched -o vendor/iwlwifi-cc-a0-59.ucode \
        -o build/aegis-stripped.elf -o build/desktop-overlay.db \
        -o user/bin/gui-installer/gui-installer.elf -o user/bin/lorica-recover/lorica-recover.elf iso
)

TZ=UTC assemble "$tmp/a"
sleep 2  # FAT timestamps have two-second granularity.
TZ=EST5 assemble "$tmp/b"
for file in recovery-rootfs.img {rootfs,esp}-{server,desktop}.img loricaos-{server,desktop}.iso; do
    cmp "$tmp/a/build/$file" "$tmp/b/build/$file"
done
echo "reproducible server and desktop images: PASS"
