#!/bin/bash
# Build with the mirrored component Makefiles and a local Glyph toolkit.
# MIRRORS holds sibling checkouts. OUT is the package output directory.
# Set HERALD_KEY for signing and CHANCERY_REPO only when publishing.
set -euo pipefail
REPO="${REPO:-$(cd "$(dirname "$0")/.." && pwd)}"
MIRRORS="${MIRRORS:-/root}"
GLYPH="${GLYPH:-$MIRRORS/glyph}"
KEY="${HERALD_KEY:-$REPO/build/herald-keys/herald-dev.key}"
arch=${1:-}
case "$arch" in
    x86_64)
        OUT="${OUT:-$HOME/x86-hpkgs}"
        if [[ -z ${CC:-} ]]; then
            (cd "$REPO" && bash tools/build-musl.sh)
            CC="$REPO/build/musl-dynamic/usr/bin/musl-gcc"
        fi
        AR="${AR:-ar}"
        STRIP="${STRIP:-strip}"
        suffix=""
        CROSS=""
        ffarch=x86_64 ;;
    arm64)
        OUT="${OUT:-$HOME/arm64-hpkgs}"
        CROSS="${ARM64_CROSS:-aarch64-linux-gnu-}"
        if [[ -z ${ARM64_CROSS:-} ]] && command -v aarch64-elf-gcc >/dev/null; then
            CROSS=aarch64-elf-
        fi
        if [[ -z ${ARM64_CC:-} ]]; then
            ARM64_CROSS="$CROSS" bash "$REPO/tools/build-arm64-userland.sh" --sysroot-only
        fi
        CC="${ARM64_CC:-$REPO/build/musl-arm64/bin/aarch64-musl-gcc}"
        AR="${CROSS}ar"
        STRIP="${STRIP:-${CROSS}strip}"
        suffix=-arm64
        ffarch=aarch64 ;;
    *) echo "usage: $0 x86_64|arm64" >&2; exit 2 ;;
esac

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp"/{glyph,packages,toolkit/lib,toolkit/include}
# The two architectures may build simultaneously from the same checkout.
cp -R "$GLYPH"/{Makefile,VERSION,lib} "$tmp/glyph/"
make -C "$tmp/glyph" clean
make -C "$tmp/glyph" MUSL_CC="$CC" AR="$AR"
cp "$tmp/glyph"/lib{glyph,citadel,audio,auth}.a "$tmp/toolkit/lib/"
cp "$tmp/glyph"/lib/{glyph,citadel,audio,libauth}/*.h "$tmp/toolkit/include/"
cp "$GLYPH/VERSION" "$tmp/toolkit/"
sdk=$(cat "$tmp/toolkit/VERSION")

# A desktop app is required on both architectures. Repository-only extras
# are optional when absent, but a failed build must stop publication.
awk 'NF && $1 !~ /^#/ {print $1}' "$REPO/tools/components.list" > "$tmp/components"
for extra in lumen-feeds lumen-2048 lumen-snake lumen-minesweeper; do
    if [[ -d "$MIRRORS/$extra" ]]; then echo "$extra" >> "$tmp/components"; fi
done

while read -r id; do
    src="$MIRRORS/$id"
    dir="$tmp/$id"
    echo "[$arch] building $id"
    # Fresh inputs only. Neither the linker nor pack.sh can pick up a
    # previous architecture's .elf, package, or signature from the mirror.
    mkdir "$dir"
    cp -R "$src"/{Makefile,VERSION,GLYPH_VERSION,src,tools,pkg} "$dir/"
    if [[ -d "$src/assets" ]]; then cp -R "$src/assets" "$dir/"; fi
    ln -s "$tmp/toolkit" "$dir/toolkit"
    opts=(MUSL_CC="$CC" ARCH="$arch" STRIP="$STRIP" HERALD_KEY="$KEY" GLYPH_VERSION="$sdk")
    if [[ $id == lumen-video ]]; then
        ffroot="$REPO"
        if [[ -f "$src/build/ffmpeg-install$suffix/lib/libavcodec.a" || -f "$src/references/ffmpeg/configure" ]]; then
            ffroot="$src"
        fi
        ffi="$ffroot/build/ffmpeg-install$suffix"
        if [[ ! -f "$ffi/lib/libavcodec.a" ]]; then
            REPO="$ffroot" CC="$CC" ARCH="$ffarch" SUFFIX="$suffix" CROSS_PREFIX="$CROSS" \
                bash "$REPO/tools/build-ffmpeg.sh"
        fi
        opts+=(FFI="$ffi")
        # ARM musl provides pthread and math in libc. Avoid host glibc archives.
        if [[ $arch == arm64 ]]; then
            opts+=('LIBS=$(FFLIBS) -Ltoolkit/lib -lcitadel -laudio -lauth -lglyph')
        fi
    fi
    make -C "$dir" "${opts[@]}" </dev/null
    pkg="$dir/$id$suffix.hpkg"
    if [[ ! -s "$pkg" || ! -s "$pkg.sig" ]]; then
        echo "[$arch] $id did not produce a complete package and signature" >&2
        exit 1
    fi
    cp "$pkg" "$pkg.sig" "$tmp/packages/"
done < "$tmp/components"

# The system release currently carries an x86-64 kernel.
if [[ $arch == x86_64 ]]; then
    HERALD_KEY="$KEY" make -C "$REPO" update-package
    pkg="$REPO/build/pkgs/loricaos-release_$(cat "$REPO/VERSION")_x86_64.hpkg"
    cp "$pkg" "$pkg.sig" "$tmp/packages/"
fi

mkdir -p "$OUT"
rm -f "$OUT"/*.hpkg "$OUT"/*.hpkg.sig
cp "$tmp/packages/"* "$OUT/"
if [[ -n ${CHANCERY_REPO:-} ]]; then
    CH="${CH:-/root/chancery/target/release/chancery}"
    cd "$CHANCERY_REPO"
    for f in "$tmp/packages/"*.hpkg; do
        "$CH" add "$f" --suite stable --component main
    done
    "$CH" publish
fi
