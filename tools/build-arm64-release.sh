#!/bin/bash
# Publish the stripped kernel, both UEFI ISOs and SHA256SUMS in OUT.
# The desktop builder packs the server first, then overlays the GUI.
set -euo pipefail
REPO="${REPO:-/root/loricaos}"
AEGIS="${AEGIS:-/root/aegis}"
export PATH="/usr/local/bin:$PATH"
VER="$(cat "$REPO/VERSION")"
OUT="${OUT:-$HOME/loricaos-$VER-arm64}"

# Ask the same Makefile that names the dist artifact, including prereleases.
KVER="$(make -s --no-print-directory -C "$AEGIS" -f Makefile.arm64 version)"
kernel="aegis-arm64-$KVER.elf"
server="loricaos-$VER-arm64-server.iso"
desktop="loricaos-$VER-arm64-desktop.iso"
echo "[arm64-release] Building Aegis $KVER and LoricaOS $VER"
make -C "$AEGIS" -f Makefile.arm64 iso dist >/dev/null

# Keep the previous release intact until all three new artifacts are ready.
# Stage on the output filesystem so each rename stays local.
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
stage="$(mktemp -d "$OUT/.arm64-release.XXXXXXXX")"
trap 'rm -rf "$stage"' EXIT
cp "$AEGIS/build/arm64/dist/$kernel" "$stage/"
SERVER_ISO="$stage/$server" ISO="$stage/$desktop" bash "$REPO/tools/build-arm64-desktop.sh"
(cd "$stage" && sha256sum "$kernel" "$server" "$desktop" > SHA256SUMS)

for name in "$kernel" "$server" "$desktop" SHA256SUMS; do
    if [ ! -s "$stage/$name" ] || [ -d "$OUT/$name" ]; then
        echo "[arm64-release] Cannot publish $name" >&2
        exit 1
    fi
done
mv -f "$stage/$kernel" "$stage/$server" "$stage/$desktop" "$stage/SHA256SUMS" "$OUT/"
echo "[arm64-release] Release ready in $OUT"
