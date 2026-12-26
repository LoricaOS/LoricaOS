#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT INT TERM

cc -std=c99 -O2 -Wall -Wextra -Werror \
    "$ROOT/tools/ext2-repair-file.c" \
    "$ROOT/user/lib/libinstall/ext2_repair.c" -o "$TMP/ext2-repair"
truncate -s 44M "$TMP/fs.ext2"
mke2fs -q -t ext2 -F -b 4096 -i 32768 "$TMP/fs.ext2"
printf 'repair-me\n' > "$TMP/payload"
debugfs -w -R "write $TMP/payload /payload" "$TMP/fs.ext2" >/dev/null 2>&1
debugfs -w -R "write $TMP/payload /second" "$TMP/fs.ext2" >/dev/null 2>&1
debugfs -w -R 'freei /payload' "$TMP/fs.ext2" >/dev/null 2>&1
debugfs -w -R 'freei /second' "$TMP/fs.ext2" >/dev/null 2>&1
debugfs -w -R 'set_super_value state 0' "$TMP/fs.ext2" >/dev/null 2>&1

set +e
"$TMP/ext2-repair" "$TMP/fs.ext2" >/dev/null 2>&1
rc=$?
set -e
test "$rc" = 3
"$TMP/ext2-repair" -y "$TMP/fs.ext2"
block=$(debugfs -R 'blocks /payload' "$TMP/fs.ext2" 2>/dev/null | awk '{print $1}')
debugfs -w -R "freeb $block" "$TMP/fs.ext2" >/dev/null 2>&1
debugfs -w -R 'set_super_value state 1' "$TMP/fs.ext2" >/dev/null 2>&1
set +e
"$TMP/ext2-repair" "$TMP/fs.ext2" >/dev/null 2>&1
rc=$?
set -e
test "$rc" = 3
"$TMP/ext2-repair" -y "$TMP/fs.ext2"
e2fsck -fn "$TMP/fs.ext2" >"$TMP/e2fsck.log" 2>&1
debugfs -R 'cat /payload' "$TMP/fs.ext2" 2>/dev/null | grep -qx repair-me
"$TMP/ext2-repair" "$TMP/fs.ext2" | grep -q CLEAN

# Repair a descriptor outside block one and a missing allocation under the
# triple-indirect root. Small groups keep this fixture fast and sparse.
image="$TMP/multi"
mke2fs -q -F -t ext2 -b 4096 -g 1024 -N 8192 -O '^resize_inode,^meta_bg' "$image" 139264
debugfs -w -R "write $TMP/payload /payload" "$image" >/dev/null 2>&1
debugfs -w -R 'fallocate /payload 268435456 268435456' "$image" >/dev/null 2>&1
debugfs -w -R 'sif /payload size 1099511631872' "$image" >/dev/null 2>&1
e2fsck -fn "$image" >"$TMP/pre-check" 2>&1
block=$(debugfs -R 'bmap /payload 268435456' "$image" 2>/dev/null)
test "$block" -gt 0
debugfs -w -R "freeb $block" "$image" >/dev/null 2>&1
printf '\000\000' | dd of="$image" bs=1 seek=$((4096 + 135 * 32 + 12)) conv=notrunc 2>/dev/null
rc=0
"$TMP/ext2-repair" "$image" || rc=$?
test "$rc" = 3
"$TMP/ext2-repair" -y "$image"
"$TMP/ext2-repair" "$image" | grep -q CLEAN
e2fsck -fn "$image" >"$TMP/post-check" 2>&1
for fs in ext3 ext4; do
    mke2fs -q -t "$fs" -F -b 4096 "$TMP/$fs" 32M
    cp "$TMP/$fs" "$TMP/original"
    if "$TMP/ext2-repair" -y "$TMP/$fs"; then exit 1; fi
    cmp "$TMP/$fs" "$TMP/original"
done
echo 'ext2-repair: PASS (dirty state, triple-indirect allocation, multi-block counters, refusal, payload)'
