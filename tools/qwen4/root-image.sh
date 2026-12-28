#!/bin/bash
# Build a private ext2 disk with the same test userland used by compute-iso.
# Never edit a source image, model, installed OS or physical device.
set -euo pipefail
script=$(realpath "$(dirname "$0")/install-runner.sh")
base=${1:?usage: root-image.sh BASE.img RUNNER MODEL.gguf OUTPUT.img}
runner=${2:?missing runner}
model=${3:?missing model}
out=${4:?missing image path}
for input in "$base" "$runner" "$model"; do test -s "$input" && test -f "$input" || exit 1; done
test ! -e "$out" && test ! -L "$out" || exit 1
work=$(mktemp -d "$(dirname "$out")/.qwen4.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
ln -s "$(realpath "$runner")" "$work/runner"
ln -s "$(realpath "$model")" "$work/weights"
draft_bytes=0
if [[ -n ${QWEN4_DFLASH:-} ]]; then
    test -s "$QWEN4_DFLASH" && test -f "$QWEN4_DFLASH" || exit 1
    export QWEN4_DFLASH="$(realpath "$QWEN4_DFLASH")"
    draft_bytes=$(stat -Lc %s "$QWEN4_DFLASH")
fi
cp --sparse=always "$base" "$work/root.img"
(
    cd "$work"
    total=$(( $(stat -Lc %s weights) + $(stat -c %s root.img) + $(stat -Lc %s runner) + draft_bytes ))
    truncate -s "$(( (total + total / 8) / 1048576 + 128 ))M" root.img
    e2fsck -pf root.img
    resize2fs root.img
    debugfs -w -R "write weights /model.gguf" root.img
    size=$(stat -Lc %s weights)
    debugfs -R 'stat /model.gguf' root.img 2>/dev/null | grep -E "Size: +$size$" >/dev/null
    bash "$script" root.img runner
)
# Aegis boots an NVMe ext2 root from its own partition type. Insert
# the GPT space in the new file without another full copy when supported.
bytes=$(stat -c %s "$work/root.img")
if fallocate --insert-range --offset 0 --length 1M "$work/root.img" 2>/dev/null; then
    disk="$work/root.img"
else
    disk="$work/nvme.img"
    dd if="$work/root.img" of="$disk" bs=1M seek=1 conv=sparse status=none
fi
truncate -s $((bytes + 2097152)) "$disk"
sgdisk -o -n "1:2048:+$((bytes/512))" -t 1:A3618F24-0C76-4B3D-0001-000000000000 \
    -c 1:LoricaOS "$disk"
sgdisk -v "$disk"
ln "$disk" "$out"
