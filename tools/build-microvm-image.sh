#!/usr/bin/env bash
# build-microvm-image.sh — assemble a Firecracker / cloud-hypervisor / qemu-microvm
# image of LoricaOS server.
#
# The pieces already exist; this just pairs them and packages a runnable bundle:
#   - the Aegis "microvm" kernel (PVH direct boot, no ACPI/PCI, virtio-mmio) —
#     fetched from the Aegis release, same mechanism as the ISO kernel.
#   - a writable virtio-blk disk prepared from the server ISO's trimmed ext2
#     ramdisk. The microVM boots it directly without a bootloader.
#
# Output: build/loricaos-microvm-<VERSION>.tar.gz containing
#   aegis-microvm.elf  rootfs.ext2  vm.json  README.md
#
# Run on a build host (the rootfs build needs the same tools as `make server-iso`).
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
cd "$REPO"

VERSION="$(cat VERSION)"
MVK_VERSION="$(cat MICROVM_KERNEL_VERSION)"
DIR="build/microvm"
BUNDLE="build/loricaos-microvm-${VERSION}.tar.gz"

echo "[microvm] LoricaOS $VERSION on Aegis microvm kernel v$MVK_VERSION"
rm -rf "$DIR"; mkdir -p "$DIR"

# 1. microVM kernel (PVH, no ACPI/PCI, virtio-mmio) — from the Aegis release.
bash tools/fetch-kernel.sh "$MVK_VERSION" "$DIR/aegis-microvm.elf" microvm

# 2. Only the ramdisk loader restores the zero tail omitted by finish_image.
# A virtio disk must expose every block in the superblock before first boot.
echo "[microvm] building server rootfs (raw ext2)"
make build/rootfs-server.img >/dev/null
source tools/rootfs-common.sh
PROFILE=microvm
OUT="$DIR/rootfs.ext2"
begin_image
cp build/rootfs-server.img "$ROOTFS_IMG"
chmod u+w "$ROOTFS_IMG"
bytes="$(LC_ALL=C "$DEBUGFS" -R stats "$ROOTFS_IMG" | awk '
    /^Block count:/ { blocks = $3 }
    /^Block size:/  { size = $3 }
    END { if (blocks > 0 && size == 4096) printf "%.0f", blocks * size }
')"
if [[ -z "$bytes" ]] || (( bytes < $(wc -c < "$ROOTFS_IMG") )); then
    echo '[microvm] invalid server ext2 geometry' >&2
    exit 1
fi
truncate -s "$bytes" "$ROOTFS_IMG"

# This is an installed server disk. As in libinstall, remove the live installer
# and its policy before Vigil checks the image. Leave the shared ISO base intact.
printf 'rm /bin/installer\nrm /etc/aegis/caps.d/installer\n' > "$COMMANDS"
finish_image full
e2fsck -fn "$OUT" >/dev/null
echo "[microvm] rootfs.ext2: $(( (bytes + 1048575) / 1048576 )) MiB"

# 3. Firecracker uses relative paths from the extracted directory. Provide
# virtio-rng for init even on a CPU without a hardware random source.
cat > "$DIR/vm.json" <<JSON
{
  "boot-source": {
    "kernel_image_path": "aegis-microvm.elf",
    "boot_args": "boot=text console=ttyS0"
  },
  "entropy": {},
  "drives": [
    {
      "drive_id": "root",
      "path_on_host": "rootfs.ext2",
      "is_root_device": true,
      "is_read_only": false
    }
  ],
  "machine-config": { "vcpu_count": 1, "mem_size_mib": 512 }
}
JSON

# 4. README with the run recipes.
cat > "$DIR/README.md" <<'MD'
# LoricaOS microVM image

A LoricaOS **server** image that boots straight into a microVM — no bootloader,
no BIOS/UEFI, no PCI. The Aegis "microvm" kernel does PVH direct boot, discovers
its disk + NIC over **virtio-mmio**, and mounts the ext2 rootfs off a virtio-blk
device. The console `login:` prompt appears on the serial port. Run the
commands below from the extracted directory.

## Contents

| File               | What it is                                              |
|--------------------|---------------------------------------------------------|
| `aegis-microvm.elf`| Aegis microvm kernel (PVH, no ACPI/PCI, virtio-mmio)    |
| `rootfs.ext2`      | LoricaOS server root filesystem (writable ext2)         |
| `vm.json`          | Firecracker config for disk, serial and virtio-rng     |

## Firecracker

Firecracker requires `/dev/kvm` and support for the `entropy` device.

```
firecracker --no-api --config-file vm.json
```

The guest uses Firecracker’s standard input and output for the serial console.
Run `poweroff` in the guest to stop the microVM.

### Networking (optional)

The default `vm.json` has no NIC (dhcp exits cleanly without one). To add one,
create a host tap and a `network-interfaces` entry:

```
sudo ip tuntap add tap0 mode tap && sudo ip addr add 172.16.0.1/24 dev tap0 && sudo ip link set tap0 up
```
then add to `vm.json`:
```
  "network-interfaces": [
    { "iface_id": "eth0", "host_dev_name": "tap0", "guest_mac": "AA:FC:00:00:00:01" }
  ]
```

## cloud-hypervisor

```
cloud-hypervisor --kernel aegis-microvm.elf --cmdline "boot=text console=ttyS0" \
  --disk path=rootfs.ext2 --serial tty --console off --cpus boot=1 --memory size=512M
```

## QEMU microvm (no KVM needed — software emulation)

```
qemu-system-x86_64 -machine microvm -global virtio-mmio.force-legacy=false \
  -kernel aegis-microvm.elf -append "boot=text console=ttyS0" \
  -drive id=root,file=rootfs.ext2,format=raw,if=none \
  -device virtio-blk-device,drive=root \
  -object rng-random,id=rng0,filename=/dev/urandom \
  -device virtio-rng-device,rng=rng0 \
  -display none -nodefaults -serial stdio -no-reboot -m 512M
```
MD

# 5. Replace the previous release only after tar and gzip finish.
COPYFILE_DISABLE=1 tar -czf "$STAGE_DIR/bundle.tar.gz" -C "$DIR" \
    aegis-microvm.elf rootfs.ext2 vm.json README.md
mv "$STAGE_DIR/bundle.tar.gz" "$BUNDLE"
echo "[microvm] -> $BUNDLE ($(( $(wc -c < "$BUNDLE") / 1048576 )) MiB)"
