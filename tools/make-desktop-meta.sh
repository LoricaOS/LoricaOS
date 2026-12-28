#!/usr/bin/env bash
# make-desktop-meta.sh — generate the signed `desktop` meta-package and append
# its herald db entry. The meta has no payload of its own; it depends on every
# component in tools/components.list, so `herald install desktop` from a repo
# resolves and pulls the whole graphical stack.
#
# Output: build/pkgs/desktop_<VER>_x86_64.hpkg (+ .sig), and the `desktop` line
# in build/desktop-overlay.db. With --image and no private key, only record the
# built-in desktop in the image DB. Never produce an unsigned package.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"

VERSION="$(cat VERSION)"
# An image can describe its built-in desktop without publishing a package.
# Explicit signing requests still require a private key, even for --image.
mode=${1:-}
if (( $# > 1 )) || [[ -n $mode && $mode != --image ]]; then
    echo "usage: $0 [--image]" >&2
    exit 2
fi
if [ -n "${HERALD_KEY:-}" ]; then
    [ -f "$HERALD_KEY" ] || { echo "make-desktop-meta: signing key not found" >&2; exit 1; }
elif [ -f tools/herald-keys/trusted_key.h ]; then
    HERALD_KEY=tools/herald-keys/herald.key
else
    HERALD_KEY=build/herald-keys/herald-dev.key
    [ -f "$HERALD_KEY" ] || bash tools/herald-keygen.sh >/dev/null
fi
LIST=tools/components.list
DB=build/desktop-overlay.db
OUT=build/pkgs
if [[ $mode == --image && ! -s $DB ]]; then
    echo "make-desktop-meta: missing component database" >&2
    exit 1
fi

stage="$(mktemp -d)"; trap 'rm -rf "$stage"' EXIT
if [ -f "$HERALD_KEY" ]; then
    deps="$(awk 'NF && $1 !~ /^#/ { print $1 }' "$LIST" | paste -sd ' ' -)"
    printf 'id=desktop\nname=LoricaOS Desktop\nversion=%s\nclass=system\ndepends=%s\n' \
        "$VERSION" "$deps" > "$stage/manifest"
    hpkg="desktop_${VERSION}_x86_64.hpkg"
    ( cd "$stage" && tar --format=ustar -cf "$hpkg" manifest )
    openssl dgst -sha256 -sign "$HERALD_KEY" -out "$stage/$hpkg.sig" "$stage/$hpkg"
    sha="$(sha256sum "$stage/$hpkg" | cut -d' ' -f1)"
    mkdir -p "$OUT"
    mv "$stage/$hpkg" "$stage/$hpkg.sig" "$OUT/"
    echo "[make-desktop-meta] -> $OUT/$hpkg"
elif [ "$mode" = --image ]; then
    sha=built-in
    echo "[make-desktop-meta] built-in desktop, no signed package produced"
else
    echo "make-desktop-meta: signing key $HERALD_KEY not found" >&2
    exit 1
fi

# Replacing the server database must retain its release record. Refresh both
# rows on a repeat run, including a switch from built-in to signed.
if [ -f "$DB" ]; then
    awk -F '\t' '$1 != "desktop" && $1 != "loricaos-release"' "$DB" > "$stage/db"
fi
printf 'loricaos-release\t%s\t\tbuilt-in\ndesktop\t%s\t\t%s\n' \
    "$VERSION" "$VERSION" "$sha" >> "$stage/db"
mv "$stage/db" "$DB"
