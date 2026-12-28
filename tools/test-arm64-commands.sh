#!/bin/bash
# Exercise ARM64 staging with the host-built ip and no network or cross tools.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
export REPO="$tmp/loricaos" COREUTILS="$tmp/coreutils" ARM64_CROSS="$tmp/test-"
export ISO="$tmp/server.iso"
mkdir -p "$REPO"/{tools,rootfs/etc,user/bin,user/lib,build/blobs-arm64,build/musl-arm64/bin}
ln -s "$root/user/bin/ip" "$REPO/user/bin/ip"
ln -s "$root/user/lib/aegis_netcfg.h" "$REPO/user/lib/aegis_netcfg.h"
for name in ip ifconfig cat; do
    mkdir -p "$COREUTILS/src/$name"
    echo "coreutils $name" > "$COREUTILS/src/$name/main.c"
done
cat > "$REPO/tools/build-arm64-userland.sh" <<'BUILD'
touch build/blobs-arm64/{shell,vigil,login}.bin
BUILD
echo 'touch "$3"' > "$REPO/tools/pack-arm64-image.sh"
printf '#!/bin/sh\nexit 0\n' > "${ARM64_CROSS}strip"
cat > "$REPO/no-interfaces.h" <<'HEADER'
#include <unistd.h>
#include <errno.h>
#define syscall(...) (errno = ENODEV, -1L)
HEADER
compiler="$REPO/build/musl-arm64/bin/aarch64-musl-gcc"
cat > "$compiler" <<'BUILD'
#!/bin/bash
set -eu
case "$*" in
    */user/bin/ip/main.c*)
        if [[ ${FAIL_IP:-} == yes ]]; then exit 1; fi
        exec cc -include "$REPO/no-interfaces.h" "$@" ;;
esac
while [[ $1 != -o ]]; do shift; done
case "$2" in
    */coreutils/*) cp "$3" "$2" ;;
    *) touch "$2" ;;
esac
BUILD
chmod +x "$compiler" "${ARM64_CROSS}strip"

builder="$root/tools/build-arm64-server.sh"
bin="$REPO/build/arm64-server/rootfs/bin"
check_commands() {
    bash "$builder"
    test -f "$ISO"
    cmp "$COREUTILS/src/cat/main.c" "$bin/cat"
    cmp "$REPO/build/blobs-arm64/ip.bin" "$bin/ip"
    cmp "$bin/ip" "$bin/ifconfig"
    "$bin/ip" addr show | grep -q '^1: lo: '
    "$bin/ifconfig" -a | grep -q '^lo: flags='
}
check_commands

# A failed rebuild must not package the previous ip.bin or either alternative.
export ISO="$tmp/failed.iso"
if FAIL_IP=yes bash "$builder"; then
    echo 'accepted a failed ip build' >&2
    exit 1
fi
test ! -e "$ISO"

# The normal coreutils release doesn't provide either command.
mv "$COREUTILS/src/"{ip,ifconfig} "$COREUTILS/"
export ISO="$tmp/normal.iso"
check_commands
echo 'ARM64 commands: PASS'
