#!/usr/bin/env bash
# Exercise the x86 parent and child Makefiles without a cross toolchain or fetches.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
cp "$root"/{Makefile,VERSION,KERNEL_VERSION} .
mkdir -p tools build/musl-dynamic/usr/lib build/bearssl-install/lib
touch tools/{build-musl.sh,patch-musl-aegis.py} build/bearssl-install/lib/libbearssl.a
libc=build/musl-dynamic/usr/lib/libc.so
echo old > "$libc"

# Use the actual source lists and local Makefiles. A stand-in compiler records
# its inputs, including the toolchain revision, in place of machine code.
for dir in user/bin/{hostname,chronos,stsh,shell,login,gui-installer} user/lib/{libauth,libinstall,glyph}; do
    mkdir -p "$dir"
    cp "$root/$dir/Makefile" "$dir/"
    for src in "$root/$dir"/*.[ch]; do touch "$dir/${src##*/}"; done
done
touch user/lib/first_boot.h user/lib/aegis_sync.h
cat > cc-stub <<'CC'
#!/bin/sh
set -eu
args="$*"
while [ "$1" != -o ]; do shift; done
echo "$PWD/$2" >> ../../../built
echo "$(cat ../../../build/musl-dynamic/usr/lib/libc.so) $args" > "$2"
CC
cat > ar <<'AR'
#!/bin/sh
set -eu
out=$2
shift 2
cat "$@" > "$out"
AR
chmod +x cc-stub ar
export PATH="$tmp:$PATH"
modified=(user/bin/{hostname/hostname.elf,chronos/chronos,stsh/stsh.elf,gui-installer/gui-installer.elf})
targets=("${modified[@]}" user/bin/login/login.elf)
host=user/bin/shell/shell.elf
build() {
    : > built
    "${MAKE:-make}" -s -j4 CC="$tmp/cc-stub" "${targets[@]}" "$host"
}
check() {
    local pattern=$1 file
    shift
    for file in "$@"; do
        grep -q -- "$pattern" "$file" || { echo "stale $file (expected $pattern)" >&2; exit 1; }
    done
}

# Set deterministic timestamps even on filesystems with coarse resolution.
find . -type f -exec touch -t 200001010000 {} +
build
check '^old ' "${targets[@]}" "$host"
find user -type f \( -name '*.elf' -o -name chronos -o -name '*.o' -o -name '*.a' \) -exec touch -t 200101010000 {} +
for dir in user/bin/{hostname,chronos,stsh,shell,gui-installer} user/lib/libinstall; do
    echo 'CFLAGS += -DNEW_RECIPE' >> "$dir/Makefile"
done
build
check -DNEW_RECIPE "${modified[@]}" "$host" user/bin/stsh/*.o user/lib/libinstall/*.{o,a}

find user -type f -exec touch -t 200201010000 {} +
echo new > "$libc"
build
check '^new ' "${targets[@]}" user/bin/stsh/*.o user/lib/{libauth,libinstall,glyph}/*.{o,a}
check '^old ' "$host"
build
test ! -s built || { echo 'unchanged inputs recompiled' >&2; cat built >&2; exit 1; }
# A change to one stsh source file should still only recompile that object.
touch -t 200301010000 "$libc"
find user/bin/stsh -type f -exec touch -t 200401010000 {} +
touch user/bin/stsh/editor.c
build
test "$(wc -l < built)" -eq 2
grep -q '/editor.o$' built
grep -q '/stsh.elf$' built
echo 'userland incremental builds: PASS'

# Check each live image independently. A unique firmware path per image
# prevents a working target from priming the cache for a broken one.
mkdir -p vendor
touch tools/gen-limine-conf.sh
echo 'echo firmware > "$1"' > tools/fetch-iwlwifi.sh
echo 'LIMINE_ISO_RULE = test -s $(IWL_FW)' > fixture.mk
for profile in desktop server desktop-dev test migration ffsmoke soak; do
    "${MAKE:-make}" -s -f Makefile -f fixture.mk "IWL_FW=vendor/$profile.ucode" \
        -o build/aegis-stripped.elf -o build/limine \
        -o build/rootfs-desktop.img -o build/rootfs-server.img \
        -o build/esp-desktop.img -o build/esp-server.img "build/loricaos-$profile.iso"
done
echo 'live ISO firmware dependencies: PASS'
