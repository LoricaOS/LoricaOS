#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/build-env.sh"
ext2_build_env
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"
OUT="${1:?usage: build-recovery-rootfs.sh <image>}"
BIN=user/bin/lorica-recover/lorica-recover.elf
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
printf 'firstboot DISK_ADMIN\nservice POWER\n' > "$tmp/policy"
truncate -s 0 "$OUT"
truncate -s 1M "$OUT"
mke2fs -q -t ext2 -F -b 1024 -N 64 -L lorica-recovery \
    -U 76066931-c908-4bd2-b359-495cdb3b5d17 \
    -E hash_seed=9b16d74c-8299-4c60-91ce-f1a179c6bf86 "$OUT"
debugfs -w -R 'mkdir /bin' "$OUT" >/dev/null 2>&1
debugfs -w -R 'mkdir /etc' "$OUT" >/dev/null 2>&1
debugfs -w -R 'mkdir /etc/aegis' "$OUT" >/dev/null 2>&1
debugfs -w -R 'mkdir /etc/aegis/caps.d' "$OUT" >/dev/null 2>&1
debugfs -w -R "write $BIN /bin/vigil" "$OUT" >/dev/null 2>&1
debugfs -w -R 'set_inode_field /bin/vigil mode 0100755' "$OUT" >/dev/null 2>&1
debugfs -w -R "write $tmp/policy /etc/aegis/caps.d/vigil" "$OUT" >/dev/null 2>&1
e2fsck -fy "$OUT" >/dev/null 2>&1
echo "[recovery] $OUT ($(du -h "$OUT" | awk '{print $1}'))"
