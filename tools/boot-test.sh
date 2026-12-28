# Shared by the x86 ISO checks. Keep the serial log available to
# the caller until exit. The ISO is read-only, so a hung VM is safe to kill.
LOG=$(mktemp)
qemu_pid=
stop_qemu() {
    if [[ -n $qemu_pid ]]; then
        local stopped=0 status=0
        if kill -KILL "$qemu_pid" 2>/dev/null; then stopped=1; fi
        wait "$qemu_pid" 2>/dev/null || status=$?
        qemu_pid=
        ((stopped && status == 137))
    fi
}
trap 'stop_qemu || true; rm -f "$LOG" "$LOG.err"' EXIT
trap 'exit 1' HUP INT TERM

# boot_iso ISO timeout ready_ere failure_ere settle_polls [extra QEMU options...]
# QEMU_TIMEOUT overrides the boot deadline in seconds. Polling works with
# macOS Bash and grep, including when the prompt has no trailing newline.
boot_iso() {
    local iso=$1 limit=${QEMU_TIMEOUT:-$2} ready=$3 reject=${4:-} settle=${5:-0}
    shift 5
    local name=${0##*/} reason= rejected stable=0
    local -x LC_ALL=C
    # A greeter can start from a static package even when every dynamic
    # service is missing its loader or a symbol. Fail the whole boot.
    reject="${reject:+$reject|}"'Error loading shared library|Error relocating |\[PANIC\]'
    if [[ ! $limit =~ ^[1-9][0-9]*$ ]]; then
        echo "QEMU_TIMEOUT must be a positive number of seconds" >&2
        return 1
    fi

    qemu-system-x86_64 -machine pc -cdrom "$iso" -boot order=d \
        -display none -vga std -nodefaults -serial stdio -no-reboot -m 2048M \
        -object rng-random,id=rng0,filename=/dev/urandom -device virtio-rng-pci,rng=rng0 \
        "$@" </dev/null >"$LOG" 2>"$LOG.err" &
    qemu_pid=$!

    local deadline=$((SECONDS + limit))
    while kill -0 "$qemu_pid" 2>/dev/null; do
        if grep -aqE "$reject" "$LOG"; then
            break
        fi
        if grep -aqE "$ready" "$LOG"; then
            # Keep checking for failures and enforce the deadline while settling.
            if (( stable >= settle )); then break; fi
            stable=$((stable + 1))
        else
            stable=0
        fi
        if (( SECONDS >= deadline )); then
            reason="timed out after ${limit}s"
            break
        fi
        sleep 0.1
    done
    stop_qemu || reason="QEMU exited before the check completed"

    # Check the finished log, including any last write before QEMU exited.
    if rejected=$(grep -am 1 -E "$reject" "$LOG"); then
        reason="unexpected serial output: $rejected"
    elif [[ -z $reason ]] && ((stable >= settle)) && grep -aqE "$ready" "$LOG"; then
        if reason=$(python3 "$(dirname "${BASH_SOURCE[0]}")/boot_evidence.py" "${name%.sh}" "$LOG" 2>&1); then
            return 0
        fi
    fi
    tail -n 10 "$LOG.err" >&2
    echo "[${name%.sh}] FAIL: ${reason:-QEMU exited} (expected $ready)" >&2
    echo '----- last 40 serial lines -----' >&2
    tail -n 40 "$LOG" >&2
    return 1
}
