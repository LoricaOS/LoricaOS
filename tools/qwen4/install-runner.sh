#!/bin/bash
# Populate the guest test service. Only run against an offline test image.
set -euo pipefail
img=$(realpath "${1:?missing test image}")
runner=$(realpath "${2:?missing executable}")
test -f "$img" && test -s "$runner" && test -f "$runner" || exit 1
companion_path=""
if [[ -n ${QWEN4_DFLASH:-} ]]; then
    companion_path=$(realpath "$QWEN4_DFLASH")
    test -f "$companion_path" && test -s "$companion_path" || exit 1
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
cp "$runner" qwen4
gpu=${QWEN4_GPU:-0}
case "$gpu" in 0|1|2|3) ;; *) exit 1 ;; esac
case "${QWEN4_LEARNED:-0}:${QWEN4_NEURAL:-0}" in
    0:0) mode= ;;
    1:0) mode=' learned' ;;
    0:1) mode=' neural' ;;
    *) exit 1 ;;
esac
if [ -n "$companion_path" ]; then
    test -z "$mode" || { echo 'Choose only one draft model' >&2; exit 1; }
    mode=' dflash2 /draft.gguf'
fi
if [ "${QWEN4_SUITE:-0}" = 1 ]; then
    threads=${QWEN4_THREADS:-4}
    [[ $threads =~ ^[1-9][0-9]?$ ]] && (( threads <= 64 )) || exit 1
    rounds=${QWEN4_ROUNDS:-4}
    draft=${QWEN4_DRAFT:-8}
    [[ $rounds =~ ^([1-9][0-9]?|100)$ && $draft =~ ^[0-8]$ ]] || exit 1
    if [ -n "$mode" ] && [ "$draft" = 0 ]; then
        echo 'A trained drafter requires QWEN4_DRAFT between 1 and 8' >&2
        exit 1
    fi
    printf 'exec /bin/qwen4 /model.gguf suite %s %s %s %s%s\n' "$threads" "$rounds" "$draft" "$gpu" "$mode" > run
elif [ "$gpu" != 0 ] || [ -n "$mode" ]; then
    echo 'GPU or trained drafting requires QWEN4_SUITE=1' >&2
    exit 1
elif [ "${QWEN4_LONG:-0}" = 1 ]; then
    printf '%s\n' 'The planets of the solar system, in order from the Sun, are' > input
    printf '%s\n' 'exec /bin/qwen4 /model.gguf - 64 4 6 </prompt.txt' > run
    debugfs -w -R 'write input /prompt.txt' "$img"
    debugfs -R 'cat /prompt.txt' "$img" 2>/dev/null | cmp - input
else
    printf '%s\n' /bin/qwen4 > run
fi
printf '%s\n' qwen4 > cmdline
printf '%s\n' oneshot > policy
if [ "$gpu" = 0 ]; then
    printf '%s\n' service > caps
else
    printf '%s\n' 'service COMPUTE' > caps
fi
svc=/etc/vigil/services/qwen4
debugfs -R 'stat /model.gguf' "$img" 2>/dev/null | grep 'Type: regular' >/dev/null
debugfs -w -f - "$img" <<EOF
mkdir $svc
write run $svc/run
write cmdline $svc/cmdline
write policy $svc/policy
write caps /etc/aegis/caps.d/qwen4
write qwen4 /bin/qwen4
set_inode_field /bin/qwen4 mode 0100755
set_inode_field /model.gguf mode 0100444
EOF
verify() {
    debugfs -R "cat $2" "$img" 2>/dev/null | cmp - "$1"
}
verify qwen4 /bin/qwen4
verify caps /etc/aegis/caps.d/qwen4
if [ -n "$companion_path" ]; then
    ln -s "$companion_path" companion
    debugfs -w -R 'write companion /draft.gguf' "$img"
    debugfs -w -R 'set_inode_field /draft.gguf mode 0100444' "$img"
    verify companion /draft.gguf
fi
for entry in run policy cmdline; do verify "$entry" "$svc/$entry"; done
e2fsck -fn "$img"
