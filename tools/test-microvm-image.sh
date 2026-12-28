#!/usr/bin/env bash
# Exercise the real packer offline with a trimmed server image and cached ELF.
set -euo pipefail
tools="$(cd "$(dirname "$0")" && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/build host"
cd "$tmp/build host"
mkdir -p bin tools vendor build unpacked
cp "$tools"/{build-microvm-image,rootfs-common,fetch-kernel}.sh tools/
unset LOCAL_KERNEL LOCAL_KERNEL_SHA256
export PATH="$PWD/bin:$PATH" LC_ALL=C
printf '#!/bin/sh\nexit 1\n' > bin/curl
chmod +x bin/curl
echo 2.0 > VERSION
echo 1.0 > MICROVM_KERNEL_VERSION
kernel=vendor/aegis-microvm-1.0.elf
echo kernel > "$kernel"
printf '1.0 aegis-microvm.elf %s\n' "$(sha256sum "$kernel" | awk '{print $1}')" > tools/kernel.sha256
printf 'build/rootfs-server.img: fixture\n\tcp fixture $@\n' > Makefile

# Use the same trimming as the ISO build, with a different logical size so
# assuming today's server size would also fail the test.
mkdir -p stage/{apps,sbin,bin,etc/aegis/caps.d}
echo keep > stage/bin/vigil
echo policy > stage/etc/aegis/caps.d/vigil
echo live > stage/bin/installer
echo policy > stage/etc/aegis/caps.d/installer
(
    source tools/rootfs-common.sh
    PROFILE=server
    OUT=fixture
    begin_image
    : > "$COMMANDS"
    mke2fs -q -t ext2 -F -b 4096 -d stage "$ROOTFS_IMG" 16M
    finish_image
)
test "$(wc -c < fixture)" -lt 16777216
chmod a-w fixture
bash tools/build-microvm-image.sh
cmp fixture build/rootfs-server.img
bundle=build/loricaos-microvm-2.0.tar.gz
tar -xzf "$bundle" -C unpacked
cmp "$kernel" unpacked/aegis-microvm.elf
disk=unpacked/rootfs.ext2
test "$(wc -c < "$disk")" -eq 16777216
e2fsck -fn "$disk" >/dev/null
for dir in bin etc/aegis/caps.d; do
    debugfs -R "cat /$dir/vigil" "$disk" 2>/dev/null | cmp - "stage/$dir/vigil"
    debugfs -R "ls -p /$dir" "$disk" 2>/dev/null > entries
    grep -q '/vigil/' entries
    if grep -q '/installer/' entries; then exit 1; fi
done

python3 - <<'PY'
import json
from pathlib import Path

out = Path("unpacked")
assert {p.name for p in out.iterdir()} == {"aegis-microvm.elf", "rootfs.ext2", "vm.json", "README.md"}
assert (out / "rootfs.ext2").stat().st_mode & 0o200
vm = json.loads((out / "vm.json").read_text())
boot = vm["boot-source"]
assert boot["kernel_image_path"] == "aegis-microvm.elf"
assert boot["boot_args"] == "boot=text console=ttyS0"
assert vm["entropy"] == {}
drive, = vm["drives"]
assert drive["path_on_host"] == "rootfs.ext2"
assert drive["is_root_device"] and not drive["is_read_only"]
qemu = (out / "README.md").read_text().split("qemu-system-x86_64 ", 1)[1].split("```", 1)[0]
for option in ("-kernel aegis-microvm.elf", "file=rootfs.ext2", "-device virtio-blk-device",
               "-device virtio-rng-device", "-display none", "-serial stdio", boot["boot_args"]):
    assert option in qemu, option
PY

# A tar failure after opening its output must leave the previous bundle intact.
cp "$bundle" previous
cat > bin/tar <<'SH'
#!/bin/sh
for arg do
    case "$arg" in *.tar.gz) echo partial > "$arg" && echo 'tar failed' >&2 ;; esac
done
exit 1
SH
chmod +x bin/tar
if bash tools/build-microvm-image.sh >log 2>&1; then exit 1; fi
grep -Fxq 'tar failed' log
cmp previous "$bundle"

# Never shrink a base that is larger than its claimed filesystem.
chmod u+w build/rootfs-server.img
truncate -s 17M build/rootfs-server.img
if bash tools/build-microvm-image.sh >log 2>&1; then exit 1; fi
grep -q 'invalid server ext2 geometry' log
cmp previous "$bundle"
echo 'microVM image: PASS'
