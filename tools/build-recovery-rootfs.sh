#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
source tools/rootfs-common.sh
ext2_build_options recovery
OUT="${1:?usage: build-recovery-rootfs.sh <image>}"
BIN=user/bin/lorica-recover/lorica-recover.elf
[[ -f "$BIN" && -s "$BIN" ]] || { echo "[recovery] missing or empty $BIN" >&2; exit 1; }
[[ ! -d "$OUT" ]] || { echo "[recovery] expected a file: $OUT" >&2; exit 1; }

tmp=$(mktemp -d "${OUT}.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
root="$tmp/root"
image="$tmp/recovery.ext2"
umask 022
mkdir -p "$root/bin" "$root/etc/aegis/caps.d"
install -m 0755 "$BIN" "$root/bin/vigil"
printf 'firstboot DISK_ADMIN\nservice POWER\n' > "$root/etc/aegis/caps.d/vigil"
"${MKE2FS:-mke2fs}" -q -t ext2 -F -b 1024 -N 64 -L lorica-recovery "${EXT2_OPTIONS[@]}" -d "$root" "$image" 1M

# mke2fs -d copies host IDs, even when the image root belongs to 0:0.
# debugfs can report a failed command on stderr and still exit successfully.
for path in /bin /bin/vigil /etc /etc/aegis /etc/aegis/caps.d /etc/aegis/caps.d/vigil; do
    printf 'set_inode_field %s uid 0\nset_inode_field %s gid 0\n' "$path" "$path"
    # With only E2FSPROGS_FAKE_TIME support, -d still copies host timestamps.
    if [[ -n ${SOURCE_DATE_EPOCH:-} ]]; then
        for field in atime mtime ctime; do
            printf 'set_inode_field %s %s @%s\n' "$path" "$field" "$SOURCE_DATE_EPOCH"
        done
    fi
done > "$tmp/owners"
if ! LC_ALL=C "${DEBUGFS:-debugfs}" -w -f "$tmp/owners" "$image" >/dev/null 2>"$tmp/errors" ||
   grep -qv '^debugfs [0-9]' "$tmp/errors"; then
    cat "$tmp/errors" >&2
    exit 1
fi
e2fsck -fn "$image" >/dev/null
mv "$image" "$OUT"
echo "[recovery] $OUT ($(du -h "$OUT" | awk '{print $1}'))"
