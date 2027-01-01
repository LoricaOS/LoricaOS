#!/usr/bin/env bash
# Rebuild Limine's BIOS and x86-64 UEFI stages from the pinned source.
# The BIOS install tool must match these stages. EFI enrollment and signing
# stay in prepare-limine-efi.sh for both the ISO and the installed ESP.
set -euo pipefail
# This is a recursive Make recipe so the Limine child shares the jobserver.
flags=${MAKEFLAGS-}
case ${flags%% *} in *n*) exit 0 ;; esac
cd "$(dirname "$0")"/../..
out=$1
here=$PWD/tools/limine-x86
read -r upstream _ < tools/limine/VERSION
read -r version sha < "$here/VERSION"
[[ $version == "$upstream" ]] || { echo "Review x86 patches for Limine $upstream" >&2; exit 1; }
export LC_ALL=C
archive=vendor/limine-src-$version.tar.xz
mkdir -p vendor "$out"
out=$(cd "$out" && pwd -P)
tmp=$(mktemp -d "$out/work.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
if [[ ! -f $archive ]]; then
    url=https://github.com/limine-bootloader/limine/releases/download/$version/limine-${version#v}.tar.xz
    curl -fLsS "$url" -o "$tmp/src.tar.xz"
    echo "$sha  $tmp/src.tar.xz" | sha256sum -c -
    mv "$tmp/src.tar.xz" "$archive"
fi
echo "$sha  $archive" | sha256sum -c -
mkdir "$tmp"/{src,obj}
tar -xJf "$archive" --strip-components=1 -C "$tmp/src"
GIT_CEILING_DIRECTORIES="$tmp" git -C "$tmp/src" apply "$here/long-mode.patch"

GIT_CEILING_DIRECTORIES="$tmp" git -C "$tmp/src" apply "$here/uefi.patch"
# The ISO uses this matching bios-install tool. Give it the same MBR disk
# ID policy as the host utility from the binary release.
patch --batch --fuzz=0 "$tmp/src/host/limine.c" < tools/limine-source-date.patch
prefix=${LIMINE_CROSS:-}
export CC_FOR_TARGET=${prefix}gcc LD_FOR_TARGET=${prefix}ld AR_FOR_TARGET=${prefix}ar
export OBJCOPY_FOR_TARGET=${prefix}objcopy OBJDUMP_FOR_TARGET=${prefix}objdump
export NM_FOR_TARGET=${prefix}nm READELF_FOR_TARGET=${prefix}readelf STRIP_FOR_TARGET=${prefix}strip
cd "$tmp/obj"
../src/configure --enable-bios --enable-bios-cd --enable-uefi-x86-64 > configure.log 2>&1 ||
    { tail -n 50 configure.log >&2; exit 1; }

# A freestanding, position-independent worker embedded directly at the
# long-mode call target. Keep it independent of the host's C library, FP
# state, red zone, unwind tables and any external functions.
cd "$tmp/src/common"
"$CC_FOR_TARGET" -O3 -DBIOS -m64 -mgeneral-regs-only -mno-red-zone -std=gnu11 \
    -nostdinc -ffreestanding -fpie -ffunction-sections -fdata-sections \
    -fno-stack-protector -fno-stack-check -fno-strict-aliasing -fno-lto \
    -fcf-protection=none -I. -Ilibc-compat -I../limine-protocol/include \
    -I../flanterm/src -I../libfdt/src -I../../obj -isystem ../freestanding-c-hdrs/include \
    -c "$here/hash_blocks.c" -o ../../obj/blocks.o
cd "$tmp/obj"
"$LD_FOR_TARGET" -m elf_x86_64 --gc-sections -T "$here/hash_blocks.ld" -o blocks.elf blocks.o
"$OBJCOPY_FOR_TARGET" -O binary -j .text blocks.elf ../src/common/hash_blocks.bin
"${MAKE:-make}" > build.log 2>&1 || { tail -n 45 build.log >&2; exit 1; }
cp bin/limine bin/limine-bios.sys bin/limine-bios-cd.bin bin/BOOTX64.EFI "$out/"
