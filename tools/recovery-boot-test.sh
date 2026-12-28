#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"
cpus="${RECOVERY_CPUS-1}"
[[ "$cpus" == 1 || "$cpus" == 2 ]] || { echo 'RECOVERY_CPUS must be 1 or 2' >&2; exit 2; }
mode=dirty
if [[ $# == 1 && $1 == --corrupt ]]; then
    mode=corrupt
elif [[ $# != 0 ]]; then
    echo "usage: $0 [--corrupt]" >&2; exit 2
fi
TMP="$(mktemp -d)"; qemu_pid=""
cleanup() { [[ -z "$qemu_pid" ]] || kill "$qemu_pid" 2>/dev/null || true; rm -rf "$TMP"; }
trap cleanup EXIT
if [[ -n "${OVMF_CODE:-}" || -n "${OVMF_VARS:-}" ]]; then
    [[ -f "${OVMF_CODE:-}" && -f "${OVMF_VARS:-}" ]] || {
        echo 'recovery-boot: provide both OVMF_CODE and OVMF_VARS files' >&2; exit 1
    }
    cp "$OVMF_VARS" "$TMP/vars.fd"
    firmware=(-drive "if=pflash,unit=0,format=raw,readonly=on,file=$OVMF_CODE"
              -drive "if=pflash,unit=1,format=raw,file=$TMP/vars.fd")
else
    OVMF="${OVMF:-/usr/share/ovmf/OVMF.fd}"
    [[ -f "$OVMF" ]] || { echo "recovery-boot: OVMF not found" >&2; exit 1; }
    firmware=(-bios "$OVMF")
fi
cc -std=c99 -O2 -Wall -Wextra -Werror tools/ext2-repair-file.c \
    user/lib/libinstall/ext2_repair.c -o "$TMP/ext2-repair"

cp build/esp-server.img "$TMP/esp.img"
cp build/rootfs-server.img "$TMP/root.ext2"
truncate -s 44M "$TMP/root.ext2"
if [[ $mode == corrupt ]]; then
    # Keep the clean flag set. Only allocation damage should trigger repair.
    document=/home/live/recovery.bin
    printf 'LoricaOS recovery\000preserve this file\n' > "$TMP/payload"
    (cd "$TMP" && debugfs -w -R "write payload $document" root.ext2)
    debugfs -R "cat $document" "$TMP/root.ext2" | cmp "$TMP/payload" -
    e2fsck -fn "$TMP/root.ext2"
    block="$(debugfs -R "bmap $document 0" "$TMP/root.ext2")"
    [[ $block =~ ^[1-9][0-9]*$ ]]
    debugfs -w -R "freeb $block" "$TMP/root.ext2"
    debugfs -w -R "freei $document" "$TMP/root.ext2"
    debugfs -w -R 'set_super_value free_blocks_count 0' "$TMP/root.ext2"
    rc=0
    e2fsck -fn "$TMP/root.ext2" >"$TMP/before.log" 2>&1 || rc=$?
    if [[ $rc != 4 ]]; then
        cat "$TMP/before.log" >&2
        echo "recovery-boot: expected uncorrected allocation errors, got e2fsck exit $rc" >&2
        exit 1
    fi
else
    debugfs -w -R 'set_super_value state 0' "$TMP/root.ext2" >/dev/null 2>&1
fi
mkdir -p "$TMP/boot"
mcopy -i "$TMP/esp.img" ::boot/aegis.old "$TMP/boot/aegis.old"
mcopy -i "$TMP/esp.img" ::boot/recovery.img "$TMP/boot/recovery.img"
kernel_hash="$(tools/blake2b.sh "$TMP/boot/aegis.old")"
recovery_hash="$(tools/blake2b.sh "$TMP/boot/recovery.img")"
cat > "$TMP/limine.conf" <<EOF
timeout: 0
editor_enabled: no
hash_mismatch_panic: yes

/LoricaOS Recovery Test
    protocol: limine
    path: boot():/boot/aegis.old#$kernel_hash
    module_path: boot():/boot/recovery.img#$recovery_hash
    cmdline: recovery_auto
EOF
mcopy -o -i "$TMP/esp.img" "$TMP/limine.conf" ::limine.conf
tools/prepare-limine-efi.sh tools/limine/BOOTX64.EFI "$TMP/limine.conf" "$TMP/BOOTX64.EFI"
tools/prepare-limine-efi.sh tools/limine/BOOTIA32.EFI "$TMP/limine.conf" "$TMP/BOOTIA32.EFI"
mcopy -o -i "$TMP/esp.img" "$TMP/BOOTX64.EFI" ::EFI/BOOT/BOOTX64.EFI
mcopy -o -i "$TMP/esp.img" "$TMP/BOOTIA32.EFI" ::EFI/BOOT/BOOTIA32.EFI

truncate -s 128M "$TMP/disk.img"
sgdisk --clear \
    --new=1:2048:18431 --typecode=1:ef00 \
    --new=2:18432:0 --typecode=2:A3618F24-0C76-4B3D-0001-000000000000 \
    "$TMP/disk.img" >/dev/null
dd if="$TMP/esp.img" of="$TMP/disk.img" bs=512 seek=2048 conv=notrunc status=none
dd if="$TMP/root.ext2" of="$TMP/disk.img" bs=512 seek=18432 conv=notrunc status=none

echo "recovery-boot: mode=$mode cpus=$cpus"
qemu-system-x86_64 -machine q35 -smp "$cpus" "${firmware[@]}" -m 2048M \
    -drive file="$TMP/disk.img",format=raw,if=none,id=root \
    -device nvme,drive=root,serial=lorica-recovery \
    -object rng-random,id=rng0,filename=/dev/urandom -device virtio-rng-pci,rng=rng0 \
    -display none -serial stdio -no-reboot >"$TMP/serial.log" 2>&1 & qemu_pid=$!
for _ in $(seq 1 60); do
    grep -q '\[RECOVERY\] PASS' "$TMP/serial.log" && break
    kill -0 "$qemu_pid" 2>/dev/null || break
    sleep 1
done
kill "$qemu_pid" 2>/dev/null || true; wait "$qemu_pid" 2>/dev/null || true; qemu_pid=""
grep -q '\[RECOVERY\] PASS' "$TMP/serial.log" || {
    echo 'recovery-boot: recovery environment did not complete' >&2
    tail -40 "$TMP/serial.log" >&2
    exit 1
}
dd if="$TMP/disk.img" of="$TMP/repaired.ext2" bs=512 skip=18432 count=90112 status=none
"$TMP/ext2-repair" "$TMP/repaired.ext2" | grep -q CLEAN
if [[ $mode == corrupt ]]; then
    grep -F 'Repair complete: block bits +1, inode bits +1, counters 1.' "$TMP/serial.log" || {
        tail -40 "$TMP/serial.log" >&2; exit 1
    }
    e2fsck -fn "$TMP/repaired.ext2"
    debugfs -R "cat $document" "$TMP/repaired.ext2" | cmp "$TMP/payload" -
    echo 'recovery-boot: PASS (block and inode bitmaps, free count, exact user bytes)'
fi
echo 'recovery-boot: PASS (retained kernel, offline root, raw-disk repair)'
