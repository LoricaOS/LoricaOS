#!/usr/bin/env bash
# Verify that the guest's tcc compiles a freestanding program and its binary
# computes sum(1..10) correctly. boot_evidence.py checks the full sequence.
set -eu
cd "$(dirname "$0")/.."
source tools/boot-test.sh

[ -x build/tcc-install/usr/local/bin/tcc ] || bash tools/build-tcc.sh
[ -f build/rootfs-server.img ] || make server-iso
bash tools/tcc-iso.sh

boot_iso build/loricaos-tcc.iso 120 'TCC_ON_AEGIS_OK' \
    '\[TCCTEST\] compile FAILED|TCC_ON_AEGIS_FAIL|tcc: error:' 5
echo "[tcc-test] PASS: tcc compiled and ran the freestanding program on LoricaOS"
LC_ALL=C grep -a 'TCC_ON_AEGIS_OK' "$LOG"
