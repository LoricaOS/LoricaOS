#!/bin/sh
# Build for the private Debian x86_64 WPE runtime, without any host libraries.
set -eu
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
: "${SYSROOT:?Set SYSROOT to the unpacked Debian development tree}"
CC=${CC:-x86_64-elf-gcc}
LD=${LD:-x86_64-elf-ld}
OUT=${OUT:-$here/../../../build/lantern/lantern-view}
mkdir -p "$(dirname "$OUT")"
obj=$(mktemp -d)
trap 'rm -f "$obj/main.o" "$obj/frame.o" "$obj/browser.o" "$obj/fault.o"; rmdir "$obj"' EXIT

inc=$SYSROOT/usr/include
lib=$SYSROOT/usr/lib/x86_64-linux-gnu
compile() {
    "$CC" -std=gnu11 -O2 -Wall -Wextra -Werror -D__linux__ -D_GNU_SOURCE \
        -nostdinc -isystem "$("$CC" -print-file-name=include)" \
        -isystem "$inc/x86_64-linux-gnu" -isystem "$inc" \
        -isystem "$inc/glib-2.0" -isystem "$lib/glib-2.0/include" \
        -isystem "$inc/libsoup-3.0" -isystem "$inc/wpe-1.0" \
        -isystem "$inc/wpe-webkit-2.0" -isystem "$inc/wpe-webkit-2.0/wpe-platform" \
        "$@"
}
set --
if [ -n "${QA_FAULT_EXTENSION:-}" ]; then
    compile -fPIC -c "$here/../qa/fault.c" -o "$obj/fault.o"
    "$LD" -shared -z noexecstack -z defs -o "$QA_FAULT_EXTENSION" "$obj/fault.o" \
        -L"$lib" -l:libWPEWebKit-2.0.so.1 -l:libgobject-2.0.so.0 -l:libglib-2.0.so.0 -l:libc.so.6
    set -- -DLANTERN_FAULT_TEST
fi
for src in main frame browser; do
    compile "$@" -c "$here/$src.c" -o "$obj/$src.o"
done

# Check indirect DSO references against the staged runtime as well as the SDK.
"$LD" -m elf_x86_64 -z noexecstack -o "$OUT" \
    --dynamic-linker /lib/lantern/ld-linux-x86-64.so.2 \
    --disable-new-dtags -rpath /lib/lantern -rpath-link "$SYSROOT/../bundle/lib/lantern:$lib" \
    "$lib/crt1.o" "$lib/crti.o" "$obj/main.o" "$obj/frame.o" "$obj/browser.o" \
    -L"$lib" -l:libWPEWebKit-2.0.so.1 -l:libgio-2.0.so.0 -l:libgobject-2.0.so.0 \
    -l:libglib-2.0.so.0 -l:libc.so.6 "$lib/crtn.o"
