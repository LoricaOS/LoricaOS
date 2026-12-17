#!/bin/sh
# fetch-coreutils.sh — download the pinned coreutils.hpkg artifact (built by the
# LoricaOS/coreutils repo's CI) and unpack its /bin payload into
# vendor/coreutils/bin/ for the base rootfs build. Mirrors fetch-kernel.sh /
# fetch-components.sh: a versioned, checksum-locked fetched dependency.
set -eu
cd "$(dirname "$0")/.."

VER="$(cat COREUTILS_VERSION)"
read -r EXPECTED FILE < tools/coreutils.sha256
test "$FILE" = "coreutils-$VER.hpkg" || { echo "Wrong coreutils pin for $VER" >&2; exit 1; }
DEST=vendor/coreutils
CACHE="$DEST/coreutils-$VER.hpkg"
URL="https://github.com/LoricaOS/coreutils/releases/download/v$VER/coreutils.hpkg"

mkdir -p "$DEST"
if [ ! -f "$CACHE" ]; then
    echo "[fetch-coreutils] coreutils v$VER"
    echo "[fetch-coreutils]   $URL"
    if ! curl -fsSL "$URL" -o "$CACHE.tmp"; then
        echo "[fetch-coreutils] ERROR: could not fetch coreutils v$VER" >&2
        echo "[fetch-coreutils] (place it at $CACHE to build offline)" >&2
        rm -f "$CACHE.tmp"; exit 1
    fi
    mv "$CACHE.tmp" "$CACHE"
else
    echo "[fetch-coreutils] using cached $CACHE"
fi

echo "$EXPECTED  $CACHE" | sha256sum -c -
# Unpack the /bin payload (everything except the manifest).
rm -rf "$DEST/bin"
tar xf "$CACHE" -C "$DEST" --exclude=manifest
touch "$DEST/.fetched"
echo "[fetch-coreutils] $(ls "$DEST/bin" | wc -l | tr -d ' ') binaries -> $DEST/bin"
