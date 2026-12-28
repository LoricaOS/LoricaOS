#!/usr/bin/env bash
# Verify the guest's make + tcc build, static musl link and computed result.
# boot_evidence.py checks the full sequence.
set -eu
cd "$(dirname "$0")/.."
source tools/boot-test.sh

[ -x build/tcc-install/usr/local/bin/tcc ] || bash tools/build-tcc.sh
[ -x build/make-install/make ]             || bash tools/build-make.sh
[ -f build/rootfs-server.img ]             || make server-iso
bash tools/self-host-iso.sh

boot_iso build/loricaos-selfhost.iso 150 'SELFHOST_OK' \
    'SELFHOST_FAIL|make(\[[0-9]+\])?: \*\*\*|tcc: error:' 5
echo "[self-host-test] PASS: make and tcc built and ran the libc program on LoricaOS"
LC_ALL=C grep -a 'SELFHOST_OK' "$LOG"
