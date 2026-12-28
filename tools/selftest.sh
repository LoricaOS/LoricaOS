#!/usr/bin/env bash
# Vigil runs /bin/selftest -> /bin/captest. Verify the expected grants and denials
# independently of the guest’s summary.
set -eu
ISO="${1:?usage: selftest.sh <loricaos-test.iso>}"
source "$(dirname "$0")/boot-test.sh"

boot_iso "$ISO" 150 '\[CAPTEST\] ALL PASS' '\[(CAPTEST|SELFTEST)\] .*FAIL' 5
echo "[selftest] PASS: all baseline checks completed before login"
LC_ALL=C grep -aE '\[SELFTEST\]|\[CAPTEST\]' "$LOG" | sed 's/^/  /'
