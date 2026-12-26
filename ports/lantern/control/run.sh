#!/bin/sh
set -eu
out=${CONTROL_DIR:-$(dirname "$0")/../../../build/lantern/control}
archive=boot.cpio
case "${1:-}" in
    '') relay=0 ;;
    --relay) relay=1 ;;
    --source) relay=2; archive=source.cpio ;;
    *) echo "usage: $0 [--relay|--source]" >&2; exit 2 ;;
esac
exec qemu-system-x86_64 -machine q35,accel=tcg -cpu max -smp 2 -m 2500M \
    -nodefaults -display none -serial stdio -monitor none -no-reboot \
    -kernel "$out/linux" -initrd "$out/$archive" \
    -append "console=ttyS0 quiet loglevel=3 panic=1 rdinit=/init lantern.relay=$relay"
