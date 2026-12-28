#!/bin/bash
# Exercise the release contract without kernel sources or a cross toolchain.
set -euo pipefail
script="$(cd "$(dirname "$0")" && pwd)/build-arm64-release.sh"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
export REPO="$tmp/loricaos" AEGIS="$tmp/aegis" OUT="$tmp/output files"
mkdir -p "$REPO/tools" "$AEGIS" "$OUT"
echo keep > "$OUT/unrelated"
echo 1.7.0 > "$REPO/VERSION"
echo 2.0.0 > "$AEGIS/VERSION"
cat > "$AEGIS/Makefile.arm64" <<'MAKE'
KVER := $(shell cat VERSION)$(if $(wildcard PRERELEASE),-$(shell cat PRERELEASE))
.PHONY: version iso dist
version:
	@echo $(KVER)
iso:
	@test "$(FAIL)" != kernel
dist:
	@mkdir -p build/arm64/dist
	@if [ "$(FAIL)" != empty-kernel ]; then echo $(KVER); fi > build/arm64/dist/aegis-arm64-$(KVER).elf
MAKE
cat > "$REPO/tools/build-arm64-desktop.sh" <<'BUILD'
set -eu
echo "server $BUILD_ID" > "$SERVER_ISO"
if [ "${FAIL:-}" = desktop ]; then exit 1; fi
echo "desktop $BUILD_ID" > "$ISO"
case "${FAIL:-}" in
    empty-server)  : > "$SERVER_ISO" ;;
    empty-desktop) : > "$ISO" ;;
esac
BUILD

# A valid checksum can still cover the wrong profile or a stale ISO.
check_release() {
    [ "$(cat "$OUT/unrelated")" = keep ]
    printf '%s\n' "$1" | cmp - "$OUT/aegis-arm64-$1.elf"
    printf 'server %s\n' "$2" | cmp - "$OUT/loricaos-1.7.0-arm64-server.iso"
    printf 'desktop %s\n' "$2" | cmp - "$OUT/loricaos-1.7.0-arm64-desktop.iso"
    (cd "$OUT" && sha256sum "aegis-arm64-$1.elf" loricaos-1.7.0-arm64-{server,desktop}.iso |
        cmp - SHA256SUMS)
}

export BUILD_ID=first
bash "$script"
check_release 2.0.0 first
export BUILD_ID=second
echo alpha.2 > "$AEGIS/PRERELEASE"
for failure in kernel desktop empty-kernel empty-server empty-desktop; do
    if FAIL="$failure" bash "$script" >/dev/null 2>&1; then
        echo "unexpected release success on $failure failure" >&2
        exit 1
    fi
    check_release 2.0.0 first
    test ! -e "$OUT/aegis-arm64-2.0.0-alpha.2.elf"
done
bash "$script"
check_release 2.0.0-alpha.2 second
printf '2.0.0\n' | cmp - "$OUT/aegis-arm64-2.0.0.elf"
echo 'ARM64 release: PASS'
