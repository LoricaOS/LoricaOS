#!/usr/bin/env bash
# Compile and package the mirrored sources in a disposable tree. Never pick
# up .elf, .hpkg, or toolkit files from an earlier build or another arch.
# REPO=OS tree, COMPONENT_ROOT=parent of source trees, GLYPH=toolkit source.
# OUT must be new or empty. A catalog includes extras and signed packages;
# an image build requires only desktop sources and no signing key.
set -euo pipefail
arch=${1:-}
profile=${2:-}
if [[ $# != 2 || ! $arch =~ ^(x86_64|arm64)$ || ! $profile =~ ^(image|catalog)$ ]]; then
    echo 'usage: build-desktop-packages.sh x86_64|arm64 image|catalog' >&2
    exit 2
fi
REPO=$(cd "${REPO:-$(dirname "$0")/..}" && pwd)
if [[ $profile == catalog && -e "$REPO/PRERELEASE" ]]; then
    echo "A source preview cannot populate the stable catalog. Use the image profile." >&2
    exit 1
fi
sources=$(cd "${COMPONENT_ROOT:-/root}" && pwd)
glyph=${GLYPH:-$sources/glyph}
make=${MAKE:-make}
suffix=
if [[ $arch == arm64 ]]; then
    cross=${ARM64_CROSS:-aarch64-linux-gnu-}
    cc=${CC:-$REPO/build/musl-arm64/bin/aarch64-musl-gcc}
    ar=${AR:-${cross}ar}
    strip=${STRIP:-${cross}strip}
    suffix=-arm64
    default_out=$HOME/arm64-hpkgs
else
    cc=${CC:-$REPO/build/musl-dynamic/usr/bin/musl-gcc}
    ar=${AR:-ar}
    strip=${STRIP:-strip}
    default_out=$HOME/x86-hpkgs
fi
out=${OUT:-$default_out}
mkdir -p "$out"
out=$(cd "$out" && pwd -P)
if [[ -n $(ls -A "$out") ]]; then
    echo "Expected a new or empty OUT directory: $out" >&2
    exit 1
fi
opts=()
if [[ $profile == catalog ]]; then
    opts+=(--extras)
    key=${HERALD_KEY:-$REPO/build/herald-keys/herald-dev.key}
    [[ -f $key ]] || { echo 'Set HERALD_KEY to a signing key for the catalog build' >&2; exit 1; }
    key=$(cd "$(dirname "$key")" && pwd)/$(basename "$key")
fi
unset HERALD_KEY
cd "$REPO"
ids=$(python3 tools/desktop_packages.py list "${opts[@]}")
sdk=$(cat GLYPH_VERSION)
[[ $(cat "$glyph/VERSION") == "$sdk" ]] || { echo "Expected Glyph $sdk" >&2; exit 1; }
cmp user/lib/glyph/lumen_proto.h "$glyph/lib/glyph/lumen_proto.h" ||
    { echo 'Setup and Glyph protocol headers differ' >&2; exit 1; }
for id in $ids; do
    [[ -f $sources/$id/Makefile && -f $sources/$id/tools/pack.sh && -s $sources/$id/VERSION ]] ||
        { echo "Required source missing: $sources/$id" >&2; exit 1; }
    [[ $(cat "$sources/$id/GLYPH_VERSION") == "$sdk" ]] ||
        { echo "$id must declare Glyph $sdk; refusing an SDK override" >&2; exit 1; }
done
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# The Stride preview pins sibling sources that predate the compact
# greeter artwork. Replay the handoff in the disposable build only.
# A sibling may already include its part of the handoff.
stage_boot_component() {
    [[ -f $REPO/PRERELEASE && $sdk == 2.0.0 ]] || return 0
    local patch="$REPO/docs/v2-boot-components.patch"
    local paths=(--exclude="$1/tests/*" --exclude="$1/README.md" --include="$1/*")
    if ! git -C "$tmp" apply --check --reverse "${paths[@]}" "$patch" 2>/dev/null; then
        git -C "$tmp" apply "${paths[@]}" "$patch"
    fi
}

mkdir "$tmp/glyph" "$tmp/packages"
cp -R "$glyph"/{lib,tools,Makefile,VERSION} "$tmp/glyph/"
stage_boot_component glyph
"$make" -s -C "$tmp/glyph" clean
"$make" -s -C "$tmp/glyph" artifact MUSL_CC="$cc" AR="$ar"
echo "Glyph $sdk SDK: $(sha256sum "$tmp/glyph/dist/glyph-$sdk.tar.gz")"

for id in $ids; do
    echo "[$arch] building $id"
    dest=$tmp/$id
    mkdir "$dest"
    cp -R "$sources/$id"/{Makefile,VERSION,GLYPH_VERSION,src,tools} "$dest/"
    for tree in assets pkg; do
        if [[ -d $sources/$id/$tree ]]; then cp -R "$sources/$id/$tree" "$dest/"; fi
    done
    case "$id" in lumen|bastion) stage_boot_component "$id" ;; esac
    cp -R "$tmp/glyph/dist/glyph-$sdk" "$dest/toolkit"
    flags=()
    if [[ $id == lumen-netman ]]; then
        ssl=${BEARSSL:-$REPO/build/bearssl-install$suffix}
        if [[ ! -f $ssl/lib/libbearssl.a ]]; then
            REPO="$REPO" CC="$cc" AR="$ar" SUFFIX="$suffix" bash tools/build-bearssl.sh
        fi
        flags+=("BEARSSL=$ssl")
    fi
    if [[ $id == lumen-video ]]; then
        ffi=${FFI:-$REPO/build/ffmpeg-install$suffix}
        if [[ ! -f $ffi/lib/libavcodec.a ]]; then
            ffarch=x86_64
            if [[ $arch == arm64 ]]; then ffarch=aarch64; fi
            REPO="$REPO" CC="$cc" ARCH="$ffarch" SUFFIX="$suffix" CROSS_PREFIX="${cross:-}" \
                bash tools/build-ffmpeg.sh
        fi
        [[ -s $ffi/lib/libavcodec.a ]] || { echo "Missing FFmpeg at $ffi" >&2; exit 1; }
        flags+=("FFI=$ffi")
        # Static cross musl supplies pthread and math in libc. Do not
        # accidentally pull the host's libm or libpthread into this link.
        if [[ $arch == arm64 ]]; then
            flags+=('LIBS=$(FFLIBS) -Ltoolkit/lib -lcitadel -laudio -lauth -lglyph')
        fi
    fi
    # Each component owns its output names (lumen.elf, video.elf,
    # component.elf) and its packing recipe.
    "$make" -s -C "$dest" MUSL_CC="$cc" ARCH="$arch" STRIP="$strip" "${flags[@]}"
    pkg=$id$suffix.hpkg
    [[ -s $dest/$pkg ]] || { echo "Missing required package: $pkg" >&2; exit 1; }
    mv "$dest/$pkg" "$tmp/packages/"
done

bash tools/make-desktop-meta.sh --package "$arch" "$tmp/packages"
python3 tools/desktop_packages.py check "$arch" "$tmp/packages" --sources "$sources" "${opts[@]}"
if [[ $profile == catalog ]]; then
    for file in "$tmp/packages/"*.hpkg; do
        openssl dgst -sha256 -sign "$key" -out "$file.sig" "$file"
    done
    if [[ $arch == x86_64 ]]; then
        HERALD_KEY="$key" "$make" update-package
        release="build/pkgs/loricaos-release_$(cat VERSION)_x86_64.hpkg"
        cp "$release" "$release.sig" "$tmp/packages/"
        python3 tools/desktop_packages.py release "$tmp/packages"
    fi
fi
cp "$tmp/packages/"* "$out/"
if [[ $profile == image ]]; then
    cp "$tmp/glyph/dist/glyph-$sdk.tar.gz" "$out/"
fi
echo "[$arch] $profile packages: $out"

# Only explicitly requested catalog builds may touch a Chancery repository.
if [[ $profile == catalog && -n ${CHANCERY_REPO:-} ]]; then
    ch=${CH:-/root/chancery/target/release/chancery}
    python3 tools/desktop_packages.py slots "$tmp/packages" "$CHANCERY_REPO"
    for file in "$tmp/packages/"*.hpkg; do
        "$ch" -C "$CHANCERY_REPO" add "$file" --suite stable --component main
    done
    "$ch" -C "$CHANCERY_REPO" publish
fi
