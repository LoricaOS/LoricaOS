#!/bin/bash
# build-arm64-release.sh — assemble the aarch64 release artifact set, mirroring
# the x86 release for arm64. Produces, in $OUT (default ~/loricaos-<ver>-arm64):
#
#   aegis-arm64-<kver>.elf              the kernel release artifact (stripped)
#   loricaos-<ver>-arm64-server.iso     text/server UEFI ISO
#   loricaos-<ver>-arm64-desktop.iso    graphical UEFI ISO
#   SHA256SUMS                          checksums over the three above
#
# The kernel in the release set must be the one in both ISOs.
# Runs on CT117; needs the mirrored component source + arm64 toolchain (same as
# build-arm64-{server,desktop}.sh).
set -euo pipefail
REPO="${REPO:-$(cd "$(dirname "$0")/.." && pwd)}"
export PATH="/usr/local/bin:$PATH"
VER="$(cat "$REPO/VERSION")"
KVER="$(cat "$REPO/KERNEL_VERSION")"
OUT="${OUT:-$HOME/loricaos-$VER-arm64}"
log(){ echo "[arm64-release] $*"; }

mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
[[ -z $(ls -A "$OUT") ]] || { log "OUT must be new or empty"; exit 1; }
log "== server and desktop ISOs =="
SERVER_ISO="$OUT/loricaos-$VER-arm64-server.iso" \
ISO="$OUT/loricaos-$VER-arm64-desktop.iso" bash "$REPO/tools/build-arm64-desktop.sh" >/dev/null
kernel="$REPO/build/arm64-server/isodir/boot/aegis.elf"
cmp "$kernel" "$REPO/build/arm64-desktop/isodir/boot/aegis.elf"
cp "$kernel" "$OUT/aegis-arm64-$KVER.elf"

# Checksums (filenames only, stable order).
( cd "$OUT" && sha256sum "aegis-arm64-$KVER.elf" \
      "loricaos-$VER-arm64-server.iso" "loricaos-$VER-arm64-desktop.iso" > SHA256SUMS )
log "release artifacts (loricaos v$VER / kernel v$KVER):"
ls -la "$OUT"
