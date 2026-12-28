#!/bin/bash
# Build the static aarch64-musl server rootfs and UEFI ISO. The desktop
# builder overlays GUI components on this same fresh rootfs after packing.
#
# Runs on the CT117 build host (aarch64-linux-gnu toolchain + xorriso + mke2fs).
# Inputs:
#   $REPO            = this loricaos checkout            (default /root/loricaos)
#   $COREUTILS       = coreutils source checkout         (default /root/coreutils)
#   $AEGIS           = built aegis kernel tree           (default /root/aegis)
# Outputs:
#   build/blobs-arm64/*.bin           the static aarch64 binaries
#   build/arm64-server/rootfs.ext2    the assembled root filesystem
#   ~/loricaos-arm64-server.iso       the bootable UEFI ISO
set -euo pipefail

REPO="${REPO:-/root/loricaos}"
COREUTILS="${COREUTILS:-/root/coreutils}"
SYSROOT="$REPO/build/musl-arm64"
CC="$SYSROOT/bin/aarch64-musl-gcc"
BIN_DIR="$REPO/build/blobs-arm64"
STAGE="$REPO/build/arm64-server/rootfs"
ISO="${ISO:-$HOME/loricaos-arm64-server.iso}"
CROSS="${ARM64_CROSS:-aarch64-linux-gnu-}"
STRIP="${CROSS}strip"

log() { echo "[arm64-server] $*"; }

cd "$REPO"

# 1. Build the musl sysroot and boot programs. Only stage optional tools
#    that succeeded this run, even if the compiler left an older output.
log "== sysroot + boot programs =="
bash tools/build-arm64-userland.sh
built=(vigil login)

# 2. Extra tools for the server and desktop.
build_tool() {
    local name="$1"
    shift
    if "$CC" -O2 -Wall -o "$BIN_DIR/$name.bin" "$@" 2>"$BIN_DIR/$name.err"; then
        "$STRIP" -s "$BIN_DIR/$name.bin"
        built+=("$name")
    else
        log "SKIP $name (see $BIN_DIR/$name.err)" >&2
    fi
}

log "== base admin tools =="
for t in vigictl hostname reboot shutdown aegisctl chronos dhcp httpd; do
    build_tool "$t" "$REPO/user/bin/$t/main.c"
done
# Both network commands need this build, even if coreutils offers alternatives.
"$CC" -O2 -Wall -o "$BIN_DIR/ip.bin" "$REPO/user/bin/ip/main.c"
"$STRIP" -s "$BIN_DIR/ip.bin"
built+=(ip)
# /bin/sh comes from user/bin/shell. The interactive stsh uses shell.bin.
build_tool sh "$REPO/user/bin/shell/main.c"

# Account management needs only these two libinstall objects. Keep them
# separate from native objects and share the authorization code with herald.
LI_DIR="$REPO/user/lib/libinstall"
for obj in credentials install_elevate; do
    "$CC" -O2 -c -o "$BIN_DIR/$obj.o" "$LI_DIR/$obj.c"
done
# First boot needs configure before Vigil can start login. A build failure
# here must stop the image build even if an older binary is still present.
"$CC" -O2 -Wall -o "$BIN_DIR/configure.bin" -I"$LI_DIR" \
    "$REPO/user/bin/configure/main.c" "$BIN_DIR/credentials.o"
"$STRIP" -s "$BIN_DIR/configure.bin"
built+=(configure)
for t in adminpw useradd; do
    build_tool "$t" -I"$LI_DIR" "$REPO/user/bin/$t/main.c" \
        "$BIN_DIR/credentials.o" "$BIN_DIR/install_elevate.o"
done

# 2c. herald — on-device package manager. Static (bearssl linked in; curl is
#     forked at runtime). Built for aarch64 with HERALD_ARCH=arm64 so it fetches
#     the arm64 slice (binary-arm64) of a Chancery multi-arch repo.
log "== herald =="
BEARSSL_A64="$REPO/build/bearssl-install-arm64"
[ -f "$REPO/build/herald-keys/trusted_key.h" ] || bash "$REPO/tools/herald-keygen.sh" >/dev/null 2>&1 || true
[ -f "$BEARSSL_A64/lib/libbearssl.a" ] || \
    REPO="$REPO" SUFFIX=-arm64 CC="$CC" AR="${CROSS}ar" bash "$REPO/tools/build-bearssl.sh" >/dev/null 2>&1 || true
# OUT points outside the source dir so this cross-build never clobbers the
# native user/bin/herald/herald.elf (which the x86_64 rootfs ships).
rm -f "$BIN_DIR/herald.bin"
if make -C "$REPO/user/bin/herald" CC="$CC" BEARSSL="$BEARSSL_A64" \
        KEYDIR="$REPO/build/herald-keys" HERALD_ARCH=arm64 \
        LIBELEVATE="$BIN_DIR/install_elevate.o" OUT="$BIN_DIR/herald.bin" \
        >"$BIN_DIR/herald.err" 2>&1; then
    "$STRIP" -s "$BIN_DIR/herald.bin"
    built+=(herald)
    log "built herald (arm64, HERALD_ARCH=arm64)"
else
    log "SKIP herald (see $BIN_DIR/herald.err)" >&2
fi

# 2d. curl — herald's network transport (static aarch64 + bearssl-arm64). Cached
#     build/curl-arm64/curl reused; else cross-built (autoconf, a few minutes).
log "== curl =="
if [ -f "$REPO/build/curl-arm64/curl" ] || \
   REPO="$REPO" CC="$CC" HOST=aarch64-linux-musl BEARSSL_INSTALL="$BEARSSL_A64" \
       STRIP="$STRIP" SUFFIX=-arm64 bash "$REPO/tools/build-curl.sh" >"$BIN_DIR/curl.err" 2>&1; then
    cp "$REPO/build/curl-arm64/curl" "$BIN_DIR/curl.bin"; "$STRIP" -s "$BIN_DIR/curl.bin"
    built+=(curl)
    log "built curl (arm64)"
else
    rm -f "$REPO/build/curl-arm64/curl"  # a failed strip can leave a partial cache
    log "SKIP curl (see $BIN_DIR/curl.err)" >&2
fi

# 3. coreutils — cross-compile every util under $COREUTILS/src/<name>/ with the
#    aarch64 musl wrapper (the Makefile's per-dir loop, but arch-retargeted).
log "== coreutils =="
CU_OUT="$BIN_DIR/coreutils"
rm -rf "$CU_OUT"; mkdir -p "$CU_OUT"
cu_n=0; cu_fail=""
for d in "$COREUTILS"/src/*/; do
    [ -d "$d" ] || continue
    n="$(basename "$d")"
    if "$CC" -O2 -Wall -o "$CU_OUT/$n" "$d"*.c 2>"$BIN_DIR/arm64-cu-$n.err"; then
        "$STRIP" -s "$CU_OUT/$n"; cu_n=$((cu_n+1))
    else
        rm -f "$CU_OUT/$n"
        cu_fail="$cu_fail $n"
    fi
done
log "coreutils built: $cu_n  failed:${cu_fail:- none}"

# 4. Assemble the rootfs staging tree.
log "== rootfs staging =="
rm -rf "$STAGE"; mkdir -p "$STAGE"/{bin,etc,home,dev,proc,tmp,run}
# 4a. /etc skeleton from the repo (passwd/shadow/group, caps.d, vigil services).
cp -a "$REPO/rootfs/etc/." "$STAGE/etc/"
# Stamp the login banner and About version from the same source as x86.
LORICA_VERSION="${LORICA_VERSION:-$(cat "$REPO/VERSION" 2>/dev/null || echo untracked)}"
for f in "$STAGE/etc/motd" "$STAGE/etc/lorica-version"; do
    [ -f "$f" ] || continue
    sed "s/__LORICA_VERSION__/$LORICA_VERSION/g" "$REPO/rootfs/etc/${f##*/}" > "$f"
done
log "version strings: $LORICA_VERSION"
# Optional: override the herald repo URL at build time (e.g. a local test repo).
[ -n "${HERALD_SOURCES:-}" ] && { mkdir -p "$STAGE/etc/herald"; echo "$HERALD_SOURCES" > "$STAGE/etc/herald/sources.list"; }
cp -a "$REPO/rootfs/home/." "$STAGE/home/" 2>/dev/null || true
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
fi
# 4c. Stage coreutils first so in-tree commands take precedence.
if (( cu_n )); then
    cp "$CU_OUT"/* "$STAGE/bin/"
fi
cp "$BIN_DIR/shell.bin" "$STAGE/bin/stsh"
for t in "${built[@]}"; do
    cp "$BIN_DIR/$t.bin" "$STAGE/bin/$t"
done
# Like rootfs.manifest, install ip under both names. argv[0] selects the format.
cp "$BIN_DIR/ip.bin" "$STAGE/bin/ifconfig"
mkdir -p "$STAGE/home/live/Pictures/screenshots"
chmod 0755 "$STAGE/bin/"*
bash "$REPO/tools/pack-arm64-image.sh" server "$STAGE" "$ISO"
