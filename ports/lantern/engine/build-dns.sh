#!/bin/sh
# Build an x86-64 glibc NSS plugin into the native overlay.
set -eu
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
sysroot=${1:?provide the staged development sysroot}
overlay=${2:?provide the native guest overlay}
cc=${CC:-x86_64-elf-gcc}
ld=${LD:-x86_64-elf-ld}
lib=$sysroot/usr/lib/x86_64-linux-gnu
name=libnss_lorica.so.2
obj=$(mktemp)
trap 'rm -f "$obj"' EXIT
"$cc" -std=gnu11 -O2 -Wall -Wextra -Werror -D__linux__ -D_GNU_SOURCE \
    -nostdinc -isystem "$("$cc" -print-file-name=include)" \
    -isystem "$sysroot/usr/include/x86_64-linux-gnu" -isystem "$sysroot/usr/include" \
    -fPIC -c "$here/nss_lorica.c" -o "$obj"
mkdir -p "$overlay/lib/lantern" "$overlay/etc"
"$ld" -m elf_x86_64 -shared -z defs -z noexecstack -soname "$name" \
    -o "$overlay/lib/lantern/$name" "$obj" -L"$lib" -l:libresolv.so.2 -l:libc.so.6
printf 'hosts: files lorica\n' > "$overlay/etc/nsswitch.conf"
