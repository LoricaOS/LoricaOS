#!/usr/bin/env bash
# Default: record the x86 desktop meta-package in the ISO. No key required.
# --package ARCH DIR: just emit the archive. Source builds sign the
# entire catalog together after checking all of its members.
set -euo pipefail
source "$(dirname "$0")/build-env.sh"
cd "$(dirname "$0")/.."
version=$(cat VERSION)
arch=x86_64
out=build/pkgs
if (( $# )); then
    if [[ $# != 3 || $1 != --package || ! $2 =~ ^(x86_64|arm64)$ ]]; then
        echo 'usage: make-desktop-meta.sh [--package x86_64|arm64 DIR]' >&2
        exit 2
    fi
    arch=$2
    out=$3
fi
mkdir -p "$out"
deps=$(python3 tools/desktop_packages.py list | paste -sd ' ' -)
stage=$(mktemp -d); trap 'rm -rf "$stage"' EXIT
printf 'id=desktop\nname=LoricaOS Desktop\nversion=%s\nclass=system\narch=%s\ndepends=%s\n' \
    "$version" "$arch" "$deps" > "$stage/manifest"
hpkg="$out/desktop_${version}_${arch}.hpkg"
# The ISO DB and the separately signed catalog must refer to identical
# bytes, independent of the builder's uid, umask, tar implementation or time.
python3 - "$stage/manifest" "$hpkg" <<'PY'
import io, os, pathlib, sys, tarfile
data = pathlib.Path(sys.argv[1]).read_bytes()
with tarfile.open(sys.argv[2], "w", format=tarfile.USTAR_FORMAT) as tar:
    info = tarfile.TarInfo("manifest")
    info.mtime = int(os.environ["SOURCE_DATE_EPOCH"])
    info.size = len(data)
    tar.addfile(info, io.BytesIO(data))
PY
rm -f "$hpkg.sig"
if (( $# )); then exit 0; fi

if [[ -n ${HERALD_KEY:-} ]]; then
    openssl dgst -sha256 -sign "$HERALD_KEY" -out "$hpkg.sig" "$hpkg"
fi

# A rebuild can change the archive hash. Record each package exactly once.
db=build/desktop-overlay.db
sha=$(sha256sum "$hpkg" | cut -d' ' -f1)
awk -F '\t' '$1 != "desktop" && $1 != "loricaos-release"' "$db" > "$stage/db"
printf 'loricaos-release\t%s\t\tbuilt-in\ndesktop\t%s\t\t%s\n' \
    "$version" "$version" "$sha" >> "$stage/db"
: > build/desktop-overlay/etc/aegis/herald/owners/desktop.list
mv "$stage/db" "$db"
echo "[make-desktop-meta] -> $hpkg"
