#!/bin/bash
# Exercise the real builders with local component mirrors. The stand-ins
# label each payload with the compiler used, then pack it into a real tar.
set -euo pipefail
tools="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export MIRRORS="$tmp/checkouts" REPO="$tmp/loricaos"
export GLYPH="$MIRRORS/glyph"
export CHANCERY_REPO="$tmp/registry" CH="$tmp/chancery"
mkdir -p "$REPO/tools" "$GLYPH"/lib/{glyph,citadel,audio,libauth} "$CHANCERY_REPO"
cp "$tools/components.list" "$REPO/tools/"
echo 1 > "$REPO/VERSION"
echo 2 > "$GLYPH/VERSION"
echo previous > "$GLYPH/libglyph.a"
cat > "$REPO/Makefile" <<'MAKE'
update-package:
	@mkdir -p build/pkgs
	@echo release > build/pkgs/loricaos-release_1_x86_64.hpkg
	@echo sig > build/pkgs/loricaos-release_1_x86_64.hpkg.sig
MAKE
cat > "$GLYPH/Makefile" <<'MAKE'
all:
	@touch libglyph.a libcitadel.a libaudio.a libauth.a
clean:
	@rm -f *.a
MAKE
for d in "$GLYPH"/lib/*; do touch "$d/$(basename "$d").h"; done
cat > "$CH" <<'SH'
#!/bin/sh
echo "$1" >> calls
SH
chmod +x "$CH"
export CC="$tmp/x86_64" ARM64_CC="$tmp/arm64"
cat > "$CC" <<'SH'
#!/bin/sh
set -eu
test -f toolkit/include/glyph.h && test -f toolkit/lib/libglyph.a || exit 2
test "$(cat toolkit/VERSION)" = 2 && test "$GLYPH_VERSION" = 2 || exit 2
while test "$1" != -o; do shift; done
id=$(cat src/main.c)
test "$id" != "${FAIL_APP:-}" || exit 42
echo "$id ${0##*/}" > "$2"
SH
cp "$CC" "$ARM64_CC"
chmod +x "$CC" "$ARM64_CC"

ids="$(awk 'NF && $1 !~ /^#/ {print $1}' "$REPO/tools/components.list") lumen-feeds"
for id in $ids; do
    dir="$MIRRORS/$id"
    mkdir -p "$dir"/{src,tools,pkg}
    echo "$id" > "$dir/src/main.c"
    echo 1 > "$dir/VERSION"
    echo 1 > "$dir/GLYPH_VERSION"
    case "$id" in
        lumen) elf=lumen.elf ;;
        lumen-video) elf=video.elf ;;
        *) elf=component.elf ;;
    esac
    echo "$elf" > "$dir/pkg/input"
    echo stale > "$dir/$elf"
    echo stale > "$dir/unrelated-arm64.hpkg"
    cat > "$dir/Makefile" <<'MAKE'
elf := $(shell cat pkg/input)
package: $(elf)
	@sh tools/pack.sh
$(elf): src/main.c
	@$(MUSL_CC) -o $@ $<
MAKE
    cat > "$dir/tools/pack.sh" <<'SH'
set -eu
id=$(cat src/main.c)
pkg="$id.hpkg"
if [ "$ARCH" = arm64 ]; then pkg="$id-arm64.hpkg"; fi
if [ "$id" = "${NO_OUTPUT:-}" ]; then exit 0; fi
cp "$(cat pkg/input)" payload
tar cf "$pkg" payload
echo sig > "$pkg.sig"
SH
done
for suffix in '' -arm64; do
    lib="$MIRRORS/lumen-video/build/ffmpeg-install$suffix/lib"
    mkdir -p "$lib"
    touch "$lib/libavcodec.a"
done
for arch in x86_64 arm64; do
    export OUT="$tmp/$arch-out"
    script="$tools/build-x86-hpkgs.sh"
    suffix=""
    if [[ $arch == arm64 ]]; then script="$tools/build-arm64-hpkgs.sh"; suffix=-arm64; fi
    bash "$script"
    for id in $ids; do
        pkg="$OUT/$id$suffix.hpkg"
        test "$(tar -xOf "$pkg" payload)" = "$id $arch"
        test -s "$pkg.sig"
    done
    test ! -e "$OUT/unrelated-arm64.hpkg"
    grep -qx previous "$GLYPH/libglyph.a"
    if [[ $arch == x86_64 ]]; then test -s "$OUT/loricaos-release_1_x86_64.hpkg"; fi
    grep -qx publish "$CHANCERY_REPO/calls"
    : > "$CHANCERY_REPO/calls"
    # A failed compile and a packer that returns 0 without output must
    # both leave the last good set alone and make no calls to Chancery.
    echo previous > "$OUT/lumen-terminal$suffix.hpkg"
    echo stale > "$MIRRORS/lumen-terminal/lumen-terminal$suffix.hpkg"
    for failure in FAIL_APP NO_OUTPUT; do
        if env "$failure=lumen-terminal" bash "$script"; then exit 1; fi
        test ! -s "$CHANCERY_REPO/calls"
        grep -qx previous "$OUT/lumen-terminal$suffix.hpkg"
    done
    echo "PASS $arch fresh payloads, compiler failure and missing output"
done
