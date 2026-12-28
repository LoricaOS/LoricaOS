#!/usr/bin/env bash
# Exercise the real image tools in a disposable tree, without a kernel build.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp"/{tools,user/bin/lorica-recover}
cp tools/{build-recovery-rootfs,rootfs-common}.sh "$tmp/tools/"
cd "$tmp"
umask 077
bin=user/bin/lorica-recover/lorica-recover.elf
image="recovery image.ext2"
printf 'fixture\0init\n' > "$bin"
printf 'firstboot DISK_ADMIN\nservice POWER\n' > policy
bash tools/build-recovery-rootfs.sh "$image"
test "$(wc -c < "$image")" -eq 1048576
e2fsck -fn "$image" >/dev/null
debugfs -R 'cat /bin/vigil' "$image" 2>/dev/null | cmp - "$bin"
debugfs -R 'cat /etc/aegis/caps.d/vigil' "$image" 2>/dev/null | cmp - policy

# ls -p emits /inode/mode/uid/gid/name/size/. Include all payload entries
# so any additional files in the privileged recovery environment fail here.
for dir in / /bin /etc /etc/aegis /etc/aegis/caps.d /lost+found; do
    debugfs -R "ls -p $dir" "$image" 2>/dev/null |
        awk -F/ -v dir="$dir" '$6 != "" && $6 != "." && $6 != ".." {
            print (dir == "/" ? "" : dir) "/" $6, $3, $4, $5
        }
        $6 == "." { listed=1 }
        END { if (!listed) exit 1 }'
done | LC_ALL=C sort > actual
diff -u - actual <<'EXPECTED'
/bin 040755 0 0
/bin/vigil 100755 0 0
/etc 040755 0 0
/etc/aegis 040755 0 0
/etc/aegis/caps.d 040755 0 0
/etc/aegis/caps.d/vigil 100644 0 0
/lost+found 040700 0 0
EXPECTED

cp "$image" original
expect_failure() {
    if bash tools/build-recovery-rootfs.sh "$image" >log 2>&1; then
        echo "unexpected recovery build success: $1" >&2
        exit 1
    fi
    cmp original "$image"
    ! compgen -G "$image.*" >/dev/null || { echo 'staging directory leaked' >&2; exit 1; }
}
SOURCE_DATE_EPOCH=invalid expect_failure "invalid build timestamp"
grep -q SOURCE_DATE_EPOCH log
printf '#!/bin/sh\necho "set_inode_field: fixture error" >&2\nexit 0\n' > fake-debugfs
chmod +x fake-debugfs
DEBUGFS=./fake-debugfs expect_failure "debugfs exits zero on error"
grep -q 'fixture error' log
dd if=/dev/urandom of="$bin" bs=1048576 count=1 2>/dev/null
expect_failure "payload does not fit"
: > "$bin"
expect_failure "empty init"
rm "$bin"
expect_failure "missing init"
echo 'recovery rootfs: PASS'
