#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT INT TERM

cc -std=c99 -O2 -Wall -Wextra -Werror \
    -I"$ROOT/user/lib/libinstall" \
    "$ROOT/tools/ext2-grow-file.c" \
    "$ROOT/user/lib/libinstall/ext2_grow.c" \
    -o "$TMP/ext2-grow-file"

truncate -s 44M "$TMP/base.ext2"
mke2fs -q -t ext2 -F -b 4096 -i 32768 -E resize=536870912 "$TMP/base.ext2"
printf 'growth-check\n' > "$TMP/payload"
debugfs -w -R "write $TMP/payload /growth-check" "$TMP/base.ext2" >/dev/null 2>&1

check_size() {
    size=$1 expected=$2 name=$3
    cp "$TMP/base.ext2" "$TMP/$name.ext2"
    truncate -s "$size" "$TMP/$name.ext2"
    "$TMP/ext2-grow-file" "$TMP/$name.ext2"
    e2fsck -fn "$TMP/$name.ext2" > "$TMP/e2fsck-$name.log" 2>&1
    blocks=$(dumpe2fs -h "$TMP/$name.ext2" 2>/dev/null |
        awk -F: '/Block count:/ { gsub(/ /, "", $2); print $2 }')
    [ "$blocks" = "$expected" ] || {
        echo "ext2-grow: $name has wrong block count: $blocks" >&2
        exit 1
    }
    debugfs -R 'cat /growth-check' "$TMP/$name.ext2" 2>/dev/null |
        grep -qx 'growth-check'
}

check_size 96M  24576  partial-first-group
check_size 137M 35072  partial-last-group
check_size 1G   262144 full-groups
check_size 16G  4194304 last-single-table
check_size 17G  4456448 multi-table

# New installs only. Ensure the recovery scanner counts the journal,
# and that a pending transaction is never treated as ordinary bitmap damage.
cc -std=c99 -O2 -Wall -Wextra -Werror "$ROOT/tools/ext2-repair-file.c" \
    "$ROOT/user/lib/libinstall/ext2_repair.c" -o "$TMP/repair"
cp "$TMP/base.ext2" "$TMP/journal"
truncate -s 192M "$TMP/journal"
"$TMP/ext2-grow-file" "$TMP/journal" --journal
e2fsck -fn "$TMP/journal"
"$TMP/repair" "$TMP/journal"
debugfs -w -R 'feature needs_recovery' "$TMP/journal" >/dev/null 2>&1
cp "$TMP/journal" "$TMP/pending"
if "$TMP/repair" -y "$TMP/journal"; then exit 1; fi
cmp "$TMP/pending" "$TMP/journal"

# A legacy image has no room for a full 2 TiB GDT. Don't repurpose its
# bitmap or existing data. Compare the whole original prefix on failure.
truncate -s 44M "$TMP/old"
mke2fs -q -t ext2 -F -b 4096 -i 32768 -E resize=12582912 "$TMP/old"
cp "$TMP/old" "$TMP/legacy"
truncate -s 2T "$TMP/legacy"
if "$TMP/ext2-grow-file" "$TMP/legacy"; then exit 1; fi
truncate -s 44M "$TMP/legacy"
cmp "$TMP/old" "$TMP/legacy"

# Exercise the actual group limit without writing 5.5 GiB of inode tables.
# 32 inodes/group still gives 524288 inodes and a complete resize map.
truncate -s 44M "$TMP/base.ext2"
mke2fs -q -t ext2 -F -b 4096 -I 256 -N 32 -E resize=536870912 "$TMP/base.ext2"
debugfs -w -R "write $TMP/payload /growth-check" "$TMP/base.ext2" >/dev/null 2>&1
check_size 3T 536870912 capped
"$TMP/repair" "$TMP/capped.ext2"
echo "ext2-grow: PASS (partial/full groups, multi-block GDT, 2 TiB ceiling, e2fsck, payload preserved)"
