#!/bin/sh
set -eu
export LC_ALL=C
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT INT TERM

cc -std=c99 -O2 -Wall -Wextra -Werror \
    "$ROOT/tools/ext2-repair-file.c" \
    "$ROOT/user/lib/libinstall/ext2_repair.c" -o "$TMP/ext2-repair"
image="$TMP/fs.ext2"
truncate -s 44M "$image"
mke2fs -q -t ext2 -F -b 4096 -i 32768 "$image"
printf 'repair-me\n' > "$TMP/payload"
debugfs -w -R "write \"$TMP/payload\" /payload" "$image" >/dev/null 2>&1

check_state() {
    dumpe2fs -h "$image" >"$TMP/header" 2>/dev/null
    grep -Eq "^Filesystem state: +$1$" "$TMP/header"
}

check_report() {
    expected=$1 status=$2 fixes=$3
    shift 3
    rc=0
    "$TMP/ext2-repair" "$@" "$image" >"$TMP/report" || rc=$?
    cat "$TMP/report"
    [ "$rc" -eq "$expected" ]
    awk -v status="$status" -v fixes="$fixes" '
        END {
            exit !(NR == 1 && NF == 6 && $1 == "ext2-repair:" && $2 == status &&
                   $3 ~ /^blocks=[1-9][0-9]*$/ && $4 ~ /^inodes=[1-9][0-9]*$/ &&
                   $5 ~ /^directories=[1-9][0-9]*$/ && $6 == "fixes=" fixes)
        }
    ' "$TMP/report"
}

check_clean() {
    check_state clean
    check_report 0 CLEAN 0/0/0
    e2fsck -fn "$image" >/dev/null
    debugfs -R 'cat /payload' "$image" >"$TMP/actual" 2>/dev/null
    cmp "$TMP/payload" "$TMP/actual"
}

repair() {
    check_report 3 NEEDS-REPAIR "$1"
    check_report 0 REPAIRED "$1" -y
    check_clean
}

check_clean
debugfs -w -R 'set_super_value state 0' "$image" >/dev/null 2>&1
check_state 'not clean'
repair 0/0/0

debugfs -R 'blocks /payload' "$image" >"$TMP/blocks" 2>/dev/null
block=$(awk 'NR == 1 && NF == 1 && $1 ~ /^[1-9][0-9]*$/ { b=$1 }
             END { if (NR != 1 || !b) exit 1; print b }' "$TMP/blocks")
debugfs -w -R "freeb $block" "$image" >/dev/null 2>&1
debugfs -R "testb $block" "$image" >"$TMP/bitmap" 2>/dev/null
grep -Fxq "Block $block not in use" "$TMP/bitmap"
check_state clean
repair 1/0/0

# freeb changes the bitmap alone. Exercise a counter mismatch separately.
debugfs -w -R 'set_super_value free_blocks_count 0' "$image" >/dev/null 2>&1
check_state clean
grep -Eq '^Free blocks: +0$' "$TMP/header"
repair 0/0/1
echo 'ext2-repair: PASS (dirty state, missing block allocation, counters, payload)'
