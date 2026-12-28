#!/bin/sh
set -eu
export LC_ALL=C

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT INT TERM

cc -std=c99 -O2 -Wall -Wextra -Werror \
    -I"$ROOT/user/lib/libinstall" \
    "$ROOT/tools/ext2-grow-file.c" \
    "$ROOT/user/lib/libinstall/ext2_grow.c" \
    -o "$TMP/ext2-grow-file"

truncate -s 44M "$TMP/base.ext2"
mke2fs -q -t ext2 -F -b 4096 -i 32768 "$TMP/base.ext2"
printf 'growth-check\n' > "$TMP/payload"
debugfs -w -R "write \"$TMP/payload\" /growth-check" "$TMP/base.ext2" >/dev/null 2>&1

# Reproduce Aegis 1.6's deleted installer inode on an otherwise valid image.
image="$TMP/base.ext2"
debugfs -w -R 'write /dev/null /installer' "$image" >/dev/null 2>&1
ino=$(debugfs -R 'stat /installer' "$image" 2>/dev/null | awk '/^Inode:/ { print $2 }')
test -n "$ino"
debugfs -w -R 'rm /installer' "$image" >/dev/null 2>&1
debugfs -w -R "set_inode_field <$ino> dtime 1" "$image" >/dev/null 2>&1
if e2fsck -fn "$image" >"$TMP/orphan" 2>&1; then
    echo "ext2-grow: failed to reproduce legacy deletion marker" >&2
    exit 1
fi
grep -q "Inode $ino was part of the orphaned inode list" "$TMP/orphan"

check_size() {
    size=$1 expected=$2 name=$3
    image="$TMP/$name.ext2"
    cp "$TMP/base.ext2" "$image"
    truncate -s "$size" "$image"
    "$TMP/ext2-grow-file" "$image"
    e2fsck -fn "$image" >/dev/null
    dumpe2fs -h "$image" >"$TMP/header" 2>/dev/null
    awk -v expected="$expected" '
        /^Block count:/ { count++; blocks = (NF == 3 && $3 == expected) }
        /^Block size:/ { size++; bytes = (NF == 3 && $3 == 4096) }
        /^Filesystem state:/ { state++; clean = (NF == 3 && $3 == "clean") }
        END { exit !(count == 1 && size == 1 && state == 1 && blocks && bytes && clean) }
    ' "$TMP/header" || {
        echo "ext2-grow: expected a clean $name filesystem with $expected 4 KiB blocks" >&2
        exit 1
    }
    debugfs -R 'cat /growth-check' "$image" >"$TMP/actual" 2>/dev/null
    cmp "$TMP/payload" "$TMP/actual"
}

check_size 96M  24576  partial-first-group
check_size 137M 35072  partial-last-group
check_size 1G   262144 full-groups
echo "ext2-grow: PASS (partial/full groups, clean e2fsck, payload preserved)"
