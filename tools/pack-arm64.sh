#!/usr/bin/env bash
# Pack a staged ARM64 profile. The live ISO owns a RAM copy; the small
# boot-only ISO mounts a separate writable disk for persistence tests.
set -euo pipefail
cd "$(dirname "$0")/.."
case "${1:-}" in
    server) mode=text; size=64M ;;
    desktop) mode=graphical; size=${ROOTFS_SIZE:-128M} ;;
    *) echo "usage: $0 server|desktop OUTPUT.iso" >&2; exit 2 ;;
esac
iso=${2:?missing output ISO}
dir=build/arm64-$1
stage=$dir/rootfs
image=$dir/rootfs.ext2
tree=$dir/isodir

for path in bin/vigil bin/stsh bin/login bin/herald bin/curl bin/cat bin/sync; do
    test -x "$stage/$path" || { echo "Missing $path" >&2; exit 1; }
done
chmod 0600 "$stage/etc/shadow" "$stage/etc/aegis/admin"
rm -f "$image"
"${MKE2FS:-mke2fs}" -q -t ext2 -b 4096 -i 32768 -d "$stage" -L aegis-arm64 "$image" "$size"
# mke2fs -d preserves the host UID. Fix ownership inside the image, not by
# running package builders as root. All staging paths are controlled here.
python3 - "$stage" "$image" <<'PY'
import os, subprocess, sys
from pathlib import Path
stage = Path(sys.argv[1])
commands = []
for entry in stage.rglob("*"):
    name = "/" + entry.relative_to(stage).as_posix()
    if any(c in name for c in '"\n\r\\'):
        sys.exit(f"Unsupported ext2 staging path: {name!r}")
    for field in ("uid", "gid"):
        commands.append(f'sif "{name}" {field} 0\n')
# debugfs returns success even for failed commands; its banner is the
# only expected stderr output. Verify the resulting image below too.
debugfs = os.environ.get("DEBUGFS", "debugfs")
p = subprocess.run([debugfs, "-w", "-f", "-", sys.argv[2]], text=True,
                   input="".join(commands), stdout=subprocess.DEVNULL,
                   stderr=subprocess.PIPE, check=True)
if any(not line.startswith("debugfs ") for line in p.stderr.splitlines()):
    sys.exit(p.stderr)
PY
e2fsck -fn "$image"
rm -rf "$tree"
mkdir -p "$tree/boot/limine" "$tree/EFI/BOOT"
bash tools/fetch-kernel.sh "$(cat KERNEL_VERSION)" "$tree/boot/aegis.elf" arm64
bash tools/fetch-limine.sh
cp tools/limine/limine-uefi-cd.bin "$tree/boot/limine/"
cp tools/limine/BOOTAA64.EFI "$tree/EFI/BOOT/"

pack() {
    cat > "$tree/boot/limine/limine.conf" <<EOF
timeout: 0

/LoricaOS arm64 ($1)
    protocol: limine
    path: boot():/boot/aegis.elf
    cmdline: boot=$mode
EOF
    if [[ -f $tree/boot/rootfs.img ]]; then
        echo '    module_path: boot():/boot/rootfs.img' >> "$tree/boot/limine/limine.conf"
    fi
    xorriso -as mkisofs -quiet -R -r -J --efi-boot boot/limine/limine-uefi-cd.bin \
        -efi-boot-part --efi-boot-image --protective-msdos-label "$tree" -o "$2"
    echo "[arm64] $2"
}
pack "$1" "$dir/boot.iso"
cp "$image" "$tree/boot/rootfs.img"
# The ramdisk loader restores trailing zero blocks. Keep the actual disk
# full-sized for block devices; only trim the initramfs (also used on Pi).
python3 - "$tree/boot/rootfs.img" <<'PY'
import sys
with open(sys.argv[1], "r+b") as f:
    end = f.seek(0, 2)
    while end:
        size = min(end, 1 << 20)
        end -= size
        f.seek(end)
        used = len(f.read(size).rstrip(b"\0"))
        if used:
            f.truncate((end + used + 4095) // 4096 * 4096)
            break
PY
pack "$1" "$iso"
