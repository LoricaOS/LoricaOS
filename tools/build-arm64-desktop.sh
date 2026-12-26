#!/bin/bash
# build-arm64-desktop.sh — arm64 graphical desktop ISO (bastion greeter + lumen
# compositor + citadel-dock), on top of the arm64 server base.
#
# Builds the required desktop packages for aarch64 (static musl),
# overlays their verified payloads and ownership lists on the server base, and
# packs a Limine UEFI ISO that boots graphical (boot=graphical → vigil runs the
# bastion greeter on the Limine framebuffer). Boot with the two virtio input
# devices:  -device virtio-keyboard-pci -device virtio-mouse-pci
#
# Needs mirrored Glyph, desktop and coreutils sources.
set -euo pipefail
REPO="${REPO:-$(cd "$(dirname "$0")/.." && pwd)}"
cd "$REPO"
STAGE="$REPO/build/arm64-desktop/rootfs"
ISO="${ISO:-$HOME/loricaos-arm64-desktop.iso}"
log(){ echo "[arm64-desktop] $*"; }

# 1. Server base — builds the staging tree + all base/coreutils binaries.
log "== server base =="
ISO="${SERVER_ISO:-$REPO/build/arm64-server/base.iso}" bash tools/build-arm64-server.sh

# 2. Consume the same packages as the arm64 catalog, without the extras.
packages=$(mktemp -d)
trap 'rm -rf "$packages"' EXIT
OUT="$packages" bash tools/build-desktop-packages.sh arm64 image
python3 tools/desktop_packages.py check arm64 "$packages" \
    --sources "${COMPONENT_ROOT:-/root}" --overlay

# 3. Keep server staging intact. Its always-on getty is server-specific.
log "== overlay desktop =="
rm -rf "$STAGE"
cp -a build/arm64-server/rootfs "$STAGE"
cp rootfs/etc/vigil/services/getty/mode "$STAGE/etc/vigil/services/getty/mode"
cp -a build/arm64-desktop/desktop-overlay/. "$STAGE/"
cp build/arm64-desktop/desktop-overlay.db "$STAGE/etc/aegis/herald/db"
# Same image-managed IPv4 editor as x86. Use an isolated checkout of the
# vendored GUI sources, never x86 objects left in the working directory.
cc="$REPO/build/musl-arm64/bin/aarch64-musl-gcc"
cp -R user/lib/glyph "$packages/glyph"
"${MAKE:-make}" -s -B -C "$packages/glyph" CC="$cc" AR="${ARM64_CROSS:-aarch64-linux-gnu-}ar"
mkdir -p "$STAGE/apps/ipconfig"
"$cc" -O2 -Wall -s -Iuser/lib/libinstall -I"$packages/glyph" \
    user/bin/ipconfig/main.c user/lib/network_profile.c "$packages/glyph/libglyph.a" \
    build/blobs-arm64/libinstall.a -o "$STAGE/apps/ipconfig/ipconfig"
install -m 0644 rootfs-desktop/apps/ipconfig/app.ini "$STAGE/apps/ipconfig/"
install -m 0644 rootfs-desktop/etc/aegis/caps.d/ipconfig "$STAGE/etc/aegis/caps.d/"
# As on x86, keep optional bundles free for later Herald installations.
for icon in "$REPO"/rootfs-desktop/apps/*/icon.png; do
    [ -f "$icon" ] || continue
    id="$(basename "$(dirname "$icon")")"
    dest="$STAGE/${icon#"$REPO"/rootfs-desktop/}"
    if [ -f "$dest" ] || grep -Fxq "lumen-$id" tools/catalog-extras.list; then
        dest="$STAGE/usr/share/icons/lorica/$id.png"
        [ ! -e "$dest" ] || continue
    fi
    mkdir -p "$(dirname "$dest")"
    install -m 0644 "$icon" "$dest"
done
log "rootfs has $(ls "$STAGE/bin" | wc -l | tr -d ' ') binaries; GUI + assets overlaid"

bash tools/pack-arm64.sh desktop "$ISO"
