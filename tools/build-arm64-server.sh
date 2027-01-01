#!/bin/bash
# build-arm64-server.sh — assemble a real aarch64 LoricaOS *server* rootfs + ISO.
#
# Phase 1 of the arm64 port: a full static-musl base userland (vigil/login/stsh
# + admin tools) plus the LoricaOS coreutils, laid into a real ext2 rootfs the
# kernel mounts, booting to an interactive login shell where `ls`, `cat`, `ps`
# etc. work — not just the embedded-blob smoke test.
#
# Everything is STATIC musl (no dynamic linker on arm64 yet), which is why the
# manifest's dynamic .elf/coreutils-.hpkg pipeline (x86) is rebuilt from source
# here instead of reused.
#
# Runs on the CT117 build host (aarch64-linux-gnu toolchain + xorriso + mke2fs).
# Inputs:
#   $REPO            = this loricaos checkout
#   $COREUTILS       = coreutils source checkout         (default /root/coreutils)
#   KERNEL_VERSION and tools/kernel.sha256 select the released ARM64 kernel.
# Outputs:
#   build/blobs-arm64/*.bin           the static aarch64 binaries
#   build/arm64-server/rootfs.ext2    the assembled root filesystem
#   ~/loricaos-arm64-server.iso       the bootable UEFI ISO
set -euo pipefail

REPO="${REPO:-$(cd "$(dirname "$0")/.." && pwd)}"
COREUTILS="${COREUTILS:-/root/coreutils}"
SYSROOT="$REPO/build/musl-arm64"
CC="$SYSROOT/bin/aarch64-musl-gcc"
BLOBS="$REPO/build/blobs-arm64"
STAGE="$REPO/build/arm64-server/rootfs"
ISO="${ISO:-$HOME/loricaos-arm64-server.iso}"
CROSS="${ARM64_CROSS:-aarch64-linux-gnu-}"
export ARM64_CROSS="$CROSS"
STRIP="${CROSS}strip"
AR="${CROSS}ar"

log() { echo "[arm64-server] $*"; }

cd "$REPO"
test "$(cat "$COREUTILS/VERSION")" = "$(cat COREUTILS_VERSION)" ||
    { log "Expected coreutils v$(cat COREUTILS_VERSION) in $COREUTILS"; exit 1; }

# 1. musl sysroot + vigil/login/stsh (reuses the existing builder).
log "== sysroot + core blobs =="
bash tools/build-arm64-userland.sh >/dev/null

# 2. Required userland. Fail on the first missing tool or compile error:
# a stale binary in BLOBS must never hide a failed build.
log "== base admin tools =="
# NOTE: 'shell' (user/bin/shell → /bin/sh) is built separately as sh.bin so it
# does NOT clobber stsh's shell.bin blob (both would otherwise be shell.bin).
SIMPLE_TOOLS=(vigictl hostname reboot shutdown aegisctl chronos ip httpd)
# Tools that need libinstall.a (+ its header) — built after it below.
# 'configure' is the Pi first-boot account setup (thin UI over libinstall); it
# builds exactly like adminpw/useradd (crypt() comes from musl libc, no -lcrypt).
INSTALL_TOOLS=(adminpw useradd configure)
for t in "${SIMPLE_TOOLS[@]}"; do
    "$CC" -O2 -Wall -s -o "$BLOBS/$t.bin" "user/bin/$t/main.c"
done
"$CC" -O2 -Wall -s -o "$BLOBS/sh.bin" user/bin/shell/main.c
"$CC" -O2 -Wall -s -o "$BLOBS/dhcp.bin" user/bin/dhcp/main.c user/lib/network_profile.c

# libinstall.a + tools that use it (adminpw, useradd). crypt() is in musl's libc.
LI_DIR="$REPO/user/lib/libinstall"
LI_LIB="$BLOBS/libinstall.a"
# These tools use only account provisioning and authorization. The x86
# disk installer and its BearSSL-backed media reader are not part of this image.
for f in credentials install_elevate; do
    "$CC" -c -O2 -I"$LI_DIR" -o "$BLOBS/$f.o" "$LI_DIR/$f.c"
done
rm -f "$LI_LIB"
"$AR" rcs "$LI_LIB" "$BLOBS/credentials.o" "$BLOBS/install_elevate.o"
"$CC" -O2 -Wall -s -I"$LI_DIR" -o "$BLOBS/netprofile.bin" \
    user/bin/netprofile/main.c user/lib/network_profile.c "$LI_LIB"
for t in "${INSTALL_TOOLS[@]}"; do
    "$CC" -O2 -Wall -s -I"$LI_DIR" -o "$BLOBS/$t.bin" "user/bin/$t/main.c" "$LI_LIB"
done

# 2c. herald — on-device package manager. Static (bearssl linked in; curl is
#     forked at runtime). Built for aarch64 with HERALD_ARCH=arm64 so it fetches
#     the arm64 slice (binary-arm64) of a Chancery multi-arch repo.
log "== herald =="
BEARSSL_A64="$REPO/build/bearssl-install-arm64"
[ -f "$BEARSSL_A64/lib/libbearssl.a" ] || \
    REPO="$REPO" SUFFIX=-arm64 CC="$CC" AR="$AR" bash tools/build-bearssl.sh
# Neither the executable nor the authorization archive may be shared with x86.
"${MAKE:-make}" -C user/bin/herald CC="$CC" BEARSSL="$BEARSSL_A64" \
    KEYDIR="$REPO/tools/herald-keys" HERALD_ARCH=arm64 \
    LIBELEVATE="$LI_LIB" OUT="$BLOBS/herald.bin"

# 2d. curl — herald's network transport (static aarch64 + bearssl-arm64). Cached
#     build/curl-arm64/curl reused; else cross-built (autoconf, a few minutes).
log "== curl =="
curl_key=$(sha256sum tools/{build-arm64-userland,build-curl,fetch-curl}.sh "$CC" \
    "$SYSROOT/usr/lib/libc.a" "$BEARSSL_A64/lib/libbearssl.a" | sha256sum | cut -d' ' -f1)
if [[ ! -s build/curl-arm64/curl || ! -f build/curl-arm64/.recipe ||
      $(cat build/curl-arm64/.recipe) != "$curl_key" ]]; then
    # Make does not track changes to configure flags in cached object files.
    rm -rf build/curl-build-arm64
    REPO="$REPO" CC="$CC" HOST=aarch64-linux-musl BEARSSL_INSTALL="$BEARSSL_A64" \
        AR="$AR" RANLIB="${CROSS}ranlib" STRIP="$STRIP" SUFFIX=-arm64 bash tools/build-curl.sh
    printf '%s\n' "$curl_key" > build/curl-arm64/.recipe
fi
cp build/curl-arm64/curl "$BLOBS/curl.bin"

# 3. coreutils — cross-compile every util under $COREUTILS/src/<name>/ with the
#    aarch64 musl wrapper (the Makefile's per-dir loop, but arch-retargeted).
log "== coreutils =="
CU_OUT="$BLOBS/coreutils"
rm -rf "$CU_OUT"; mkdir -p "$CU_OUT"
for d in "$COREUTILS"/src/*/; do
    n="$(basename "$d")"
    "$CC" -O2 -Wall -s -o "$CU_OUT/$n" "$d"*.c
done

# 4. Assemble the rootfs staging tree.
log "== rootfs staging =="
rm -rf "$STAGE"; mkdir -p "$STAGE"/{bin,sbin,apps,etc,home,dev,proc,tmp,run}
# 4a. /etc skeleton from the repo (passwd/shadow/group, caps.d, vigil services).
cp -a "$REPO/rootfs/etc/." "$STAGE/etc/"
# /etc/motd and /etc/lorica-version ship a __LORICA_VERSION__ placeholder that
# the x86 packer (build-rootfs.sh) substitutes at pack time. Do the same here —
# without it lumen's About window read the literal placeholder off the arm64
# rootfs and showed "Version __LORICA_VERSION__".
LORICA_VERSION="${LORICA_VERSION:-$(cat "$REPO/VERSION" 2>/dev/null || echo untracked)}"
for f in "$STAGE/etc/motd" "$STAGE/etc/lorica-version"; do
    [ -f "$f" ] || continue
    sed "s/__LORICA_VERSION__/$LORICA_VERSION/g" "$f" > "$f.new"
    mv "$f.new" "$f"
done
log "version strings: $LORICA_VERSION"
# Optional: override the herald repo URL at build time (e.g. a local test repo).
[ -n "${HERALD_SOURCES:-}" ] && { mkdir -p "$STAGE/etc/herald"; echo "$HERALD_SOURCES" > "$STAGE/etc/herald/sources.list"; }
cp -a "$REPO/rootfs/home/." "$STAGE/home/"
mkdir -p "$STAGE/etc/aegis/herald/owners" "$STAGE/etc/ssl/certs"
cp tools/cacert.pem "$STAGE/etc/ssl/certs/ca-certificates.crt"
# 4b. Prune dev/test vigil services — keep getty (→ login), dhcp (→ networking,
#     so the server gets an IP at boot; needed for herald remote fetch) and
#     chronos (→ NTP; without it the clock sits at 00:00 from boot, which is
#     what the Pi 5 was showing).
if [ -d "$STAGE/etc/vigil/services" ]; then
    for s in "$STAGE/etc/vigil/services"/*/; do
        case "$(basename "$s")" in
            getty|dhcp|chronos) ;;          # keep
            *) rm -rf "$s" ;;               # drop dltest/smpstress/stresssoak/...
        esac
    done
    # The server image has NO greeter, so its console getty must run regardless
    # of the kernel's boot= mode. The Pi 5 native kernel hardcodes
    # `boot=graphical` (the live-desktop cmdline), which would otherwise skip
    # the text-moded getty and leave a server with no login at all. Blank the
    # mode → always-run (the mode gate only matters on the desktop image, where
    # getty and bastion coexist and boot= picks one).
    [ -f "$STAGE/etc/vigil/services/getty/mode" ] && : > "$STAGE/etc/vigil/services/getty/mode"
fi
# 4c. Base binaries → /bin.
cp "$BLOBS/vigil.bin"  "$STAGE/bin/vigil"
cp "$BLOBS/login.bin"  "$STAGE/bin/login"
cp "$BLOBS/shell.bin"  "$STAGE/bin/stsh"   # 'shell' blob == stsh (interactive)
for t in "${SIMPLE_TOOLS[@]}" "${INSTALL_TOOLS[@]}" sh herald curl dhcp netprofile; do
    cp "$BLOBS/$t.bin" "$STAGE/bin/$t"
done
cp "$STAGE/bin/ip" "$STAGE/bin/ifconfig"
cp "$CU_OUT"/* "$STAGE/bin/"
cp "$STAGE/bin/test" "$STAGE/bin/["
mkdir -p "$STAGE/home/live/Pictures/screenshots"
chmod 0755 "$STAGE/bin/"*
log "rootfs has $(ls "$STAGE/bin" | wc -l | tr -d ' ') binaries in /bin"
bash tools/pack-arm64.sh server "$ISO"
