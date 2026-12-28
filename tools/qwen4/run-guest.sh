#!/bin/bash
# Disk-backed KVM benchmark. Always use a fresh ephemeral overlay.
set -eu
iso=${1:?usage: run-guest.sh BOOT.iso NVME.img NEW-LOG}
disk=${2:?missing guest image}
log=${3:?missing log output}
ovmf=${OVMF_DIR:-/usr/share/OVMF}
test -f "$disk" && test -s "$iso" && test ! -e "$log" || exit 1
cpus=${QWEN4_CPUS:-4}
[[ $cpus =~ ^[1-9][0-9]?$ ]] && (( cpus <= 64 )) || exit 1
devices=()
# The host must already have assigned the graphics and audio functions
# to VFIO. This script never rebinds a device or stops a host service.
if [ -n "${QWEN4_VFIO_SLOT:-}" ]; then
    [[ $QWEN4_VFIO_SLOT =~ ^[[:xdigit:]]{4}:[[:xdigit:]]{2}:[[:xdigit:]]{2}$ ]] || exit 1
    for fn in 0 1; do
        driver=$(readlink "/sys/bus/pci/devices/$QWEN4_VFIO_SLOT.$fn/driver")
        test "${driver##*/}" = vfio-pci
    done
    devices=(-device pcie-root-port,id=rp1,chassis=1,slot=4
        -device "vfio-pci,host=$QWEN4_VFIO_SLOT.0,bus=rp1,addr=0x0,multifunction=on,rombar=0"
        -device "vfio-pci,host=$QWEN4_VFIO_SLOT.1,bus=rp1,addr=0x0.1"
        -fw_cfg name=opt/ovmf/X-PciMmio64Mb,string=65536)
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp "$ovmf/OVMF_VARS_4M.fd" "$work/vars"
ln -s "$(realpath "$disk")" "$work/disk"
( set -C; : >"$log" )
# Supply the monitor with an ACPI power event only after model teardown.
# The monitor can close its pipe when the guest powers off. Use QEMU's
# exit status followed by checks on the complete serial log.
(
    # Early FAIL diagnostics precede model teardown. Allow the process
    # to release its projection lease before asking init to stop services.
    failed=0
    for i in $(seq 1 3040); do
        if grep -Eq '\[Q4\] (PASS|FAIL teardown complete)|PANIC|no init at|unhandled exception' "$log"; then break; fi
        if grep -Fq '[Q4] FAIL' "$log"; then
            (( ++failed < 120 )) || break
        fi
        if [ $((i % 40)) = 0 ]; then echo 'info status'; fi
        sleep .25
    done
    sleep 1
    echo system_powerdown
    for i in $(seq 1 360); do
        if grep -Fq 'System halted' "$log"; then break; fi
        sleep .25
    done
    echo quit
) | timeout -k 5 900 qemu-system-x86_64 -machine q35,accel=kvm \
    "${devices[@]}" -cpu host,host-phys-bits=on -smp "$cpus" -m 38G -nic none -no-reboot \
    -display none -monitor stdio -serial "file:$log" -vga std \
    -global VGA.xres=800 -global VGA.yres=600 \
    -drive "if=pflash,format=raw,readonly=on,file=$ovmf/OVMF_CODE_4M.fd" \
    -drive "if=pflash,format=raw,file=$work/vars" -cdrom "$iso" -boot order=d \
    -object rng-random,id=rng0,filename=/dev/urandom -device virtio-rng-pci,rng=rng0 \
    -drive "if=none,id=testroot,file=$work/disk,format=raw,snapshot=on" \
    -device nvme,drive=testroot,serial=LORICAQ4 >/dev/null
grep -Fq '[Q4] PASS' "$log"
grep -Fq '[AEGIS] System halted.' "$log"
if [ -n "${QWEN4_VFIO_SLOT:-}" ]; then
    grep -Fq 'inference drained completed=' "$log"
    grep -Fq 'RISC-V halted' "$log"
fi
