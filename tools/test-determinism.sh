#!/usr/bin/env bash
# Exercise the x86 media recipes offline with a tiny substitute payload.
# Requires the pinned Limine release in vendor/ (or pass the archive path).
set -euo pipefail
cd "$(dirname "$0")/.."
read -r version _ < tools/limine/VERSION
archive=${1:-vendor/limine-$version.tar.xz}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
unset SECURE_BOOT_KEY SECURE_BOOT_CERT
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1700000001}

fixture() {
    local dir=$tmp/$1 mask=$2
    shift 2
    mkdir -p "$dir"/{tools/limine,vendor,build/desktop-overlay/bin}
    cp Makefile VERSION KERNEL_VERSION "$dir/"
    cp tools/{build-env,build-rootfs,build-recovery-rootfs,assemble-desktop-rootfs}.sh \
       tools/{blake2b,gen-limine-conf,prepare-limine-efi,fetch-limine}.sh \
       tools/{build-install-media.py,limine-source-date.patch,catalog-extras.list} \
       tools/{desktop_packages.py,test-boot-assets.py} "$dir/tools/"
    cp tools/limine/VERSION "$dir/tools/limine/"
    cp "$archive" "$dir/vendor/limine-$version.tar.xz"
    cp -R rootfs rootfs-desktop "$dir/"
    (
        cd "$dir"
        # Only boot metadata and filesystem contents are under test.
        cp /bin/true build/aegis-stripped.elf
        printf 'build/aegis-stripped.elf /bin/installer\n' >rootfs.manifest
        for name in lorica-recover startup-chime gui-installer disk-utility ipconfig; do
            mkdir -p "user/bin/$name"
            cp /bin/true "user/bin/$name/$name.elf"
        done
        for name in "$@"; do echo "$name" > "build/desktop-overlay/bin/$name"; done
        cat >> Makefile <<'MAKE'
fixture: $(LIMINE_BIN)
	AEGIS_PROFILE=server bash tools/build-rootfs.sh $(ROOTFS_SERVER)
	AUTOLOGIN=live bash tools/assemble-desktop-rootfs.sh build/live.img
	bash tools/build-recovery-rootfs.sh $(RECOVERY_ROOTFS)
	$(call ESP_RULE,$(ESP_DESKTOP),installed)
	$(call LIMINE_ISO_RULE,build/test.iso,build/tree,live,build/live.img,$(ESP_DESKTOP))
MAKE
        umask "$mask"
        make -s fixture IWL_FW=
        python3 -B tools/test-boot-assets.py --esp build/esp-desktop.img --profile desktop \
            --kernel build/aegis-stripped.elf --recovery build/recovery-rootfs.img
        for loader in BOOTIA32.EFI BOOTX64.EFI; do
            mtype -i build/tree/boot/limine/uefi-boot.img "::EFI/BOOT/$loader" |
                cmp - "build/tree/EFI/BOOT/$loader"
        done
    )
}

fixture first 077 z a
sleep 3  # Cross the two-second FAT timestamp boundary.
fixture another-path 022 a z
for file in rootfs-server.img live.img recovery-rootfs.img esp-desktop.img \
            tree/boot/esp.img tree/boot/limine/uefi-boot.img test.iso; do
    cmp "$tmp/first/build/$file" "$tmp/another-path/build/$file"
    echo "identical $file"
done
