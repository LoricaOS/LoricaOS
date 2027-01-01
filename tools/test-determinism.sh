#!/usr/bin/env bash
# Exercise the x86 media recipes offline with a tiny substitute payload.
# Requires the pinned Limine binary and source releases in vendor/ or as arguments.
set -euo pipefail
cd "$(dirname "$0")/.."
read -r version _ < tools/limine/VERSION
archive=${1:-vendor/limine-$version.tar.xz}
source_archive=${2:-vendor/limine-src-$version.tar.xz}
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
       tools/{build-install-media.py,build-esp.py,packed_disk.py,limine-source-date.patch,catalog-extras.list} \
       tools/{desktop_packages.py,test-boot-assets.py} "$dir/tools/"
    cp tools/limine/VERSION "$dir/tools/limine/"
    cp -R tools/limine-x86 "$dir/tools/"
    cp "$archive" "$dir/vendor/limine-$version.tar.xz"
    cp "$source_archive" "$dir/vendor/limine-src-$version.tar.xz"
    cp -R rootfs rootfs-desktop "$dir/"
    (
        cd "$dir"
        # Only boot metadata and filesystem contents are under test.
        cp /bin/true build/aegis-stripped.elf
        printf 'build/aegis-stripped.elf /bin/installer\nbuild/data /etc/data\n' >rootfs.manifest
        for name in lorica-recover startup-chime gui-installer disk-utility ipconfig; do
            mkdir -p "user/bin/$name"
            cp /bin/true "user/bin/$name/$name.elf"
        done
        for name in "$@"; do echo "$name" > "build/desktop-overlay/bin/$name"; done
        cat >> Makefile <<'MAKE'
fixture:
	AEGIS_PROFILE=server bash tools/build-rootfs.sh $(ROOTFS_SERVER)
	AUTOLOGIN=live bash tools/assemble-desktop-rootfs.sh build/live.img
	bash tools/build-recovery-rootfs.sh $(RECOVERY_ROOTFS)
media: $(EFI_TOOLS) $(LIMINE_X86_FILES)
	$(call ESP_RULE,build/$(FORMAT)/esp.img,installed)
	$(call LIMINE_ISO_RULE,build/$(FORMAT)/test.iso,build/$(FORMAT)/tree,live,build/live.img,build/$(FORMAT)/esp.img)
MAKE
        umask "$mask"
        # Vary the inputs too. A recipe that resets umask still sees the
        # permissions of files created before the recipe ran.
        printf 'fixture\n' >build/data
        if [[ $mask == 077 ]]; then
            chmod -R go-rwx rootfs
        else
            chmod 0664 rootfs/etc/aegis/caps.d/vigil
        fi
        make -s fixture IWL_FW=
        for fs in build/rootfs-server.img build/live.img; do
            for private in /etc/shadow /etc/aegis/admin; do
                debugfs -R "stat $private" "$fs" | grep -E 'Type: +regular +Mode: +0600 '
            done
            for data in /etc/data /etc/aegis/caps.d/vigil; do
                debugfs -R "stat $data" "$fs" | grep -E 'Type: +regular +Mode: +0644 '
            done
        done
        for format in plain indexed; do
            if [[ $format == indexed ]]; then
                # Advertise the same feature the real kernel uses to opt in.
                python3 -B -c 'from tools.packed_disk import FEATURE; import sys; sys.stdout.buffer.write(FEATURE)' >> build/aegis-stripped.elf
            fi
            mkdir -p "build/$format"
            make -s media FORMAT="$format" IWL_FW=
            python3 -B tools/test-boot-assets.py --esp "build/$format/esp.img" --profile desktop \
                --kernel build/aegis-stripped.elf --recovery build/recovery-rootfs.img
            optical="build/$format/tree/boot/limine/uefi-boot.img"
            fsck.fat -n "$optical"
            tail -c 512 "$optical" | cmp -n 512 - /dev/zero
            for loader in BOOTIA32.EFI BOOTX64.EFI; do
                mtype -i "$optical" "::EFI/BOOT/$loader" |
                    cmp - "build/$format/tree/EFI/BOOT/$loader"
            done
        done
    )
}

fixture first 077 z a
sleep 3  # Cross the two-second FAT timestamp boundary.
fixture another-path 022 a z
for file in rootfs-server.img live.img recovery-rootfs.img \
            {plain,indexed}/{esp.img,tree/boot/{rootfs.img,esp.img,limine/uefi-boot.img},test.iso}; do
    cmp "$tmp/first/build/$file" "$tmp/another-path/build/$file"
    echo "identical $file"
done
