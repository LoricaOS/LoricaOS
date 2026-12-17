#!/usr/bin/env python3
"""Exercise normal console logouts on a diskless x86 LoricaOS live server ISO.

The last login must still run a command. Use --exits 0 to check initial
login alone, or --exits 2 for a short turnover control.
"""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile
import time

from qemu_guest import qemu


# stsh redraws the prompt with CR on every keystroke. Only LF starts a new one.
PROMPT = rb"\nlive@loricaos:~[#$] "
GETTY = rb"\ngetty[ \t]+([A-Za-z]{1,16})[ \t]+(\d{1,10})[ \t]+(\d{1,10})\b"


def check_log(output):
    for marker in (b"PANIC", b"Login incorrect", b"[VIGIL-ERROR] getty:"):
        if marker in output:
            raise RuntimeError(f"guest reported {marker.decode()}")


def expect(vm, pattern, stage, timeout=15):
    """Consume a fresh match without dumping the login transcript on failure."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        output = vm.log.read_bytes()
        check_log(output)
        fresh = output[vm.offset:]
        match = re.search(pattern, fresh)
        if match:
            vm.offset += match.end()
            return fresh[:match.start()]
        time.sleep(.1)
    raise RuntimeError(f"timed out after {timeout}s waiting for {stage}")


def send(vm, line):
    # Nothing already buffered before this input can be its response.
    vm.offset = vm.log.stat().st_size
    vm.line(line)


def getty_status(reply):
    # vigictl can print a valid getty row and then fail on a later service.
    # A fresh, standalone success line cannot come from the command echo.
    if b"ok" not in reply.splitlines():
        raise RuntimeError("vigictl status did not complete successfully")
    rows = re.findall(GETTY, reply)
    if len(rows) != 1:
        raise RuntimeError(f"expected one getty row, got {len(rows)}")
    state, pid, restarts = (field.decode() for field in rows[0])
    if state != "Running" or not int(pid):
        raise RuntimeError(f"unexpected getty state: {state} pid={pid}")
    return pid, restarts


def exercise(vm, exits, failed_command=False):
    for number in range(1, exits + 2):
        try:
            expect(vm, rb"\nlogin: ", "login:", 150 if number == 1 else 15)
            send(vm, "live")  # Public live-media fixture, as in test-job-control.py.
            expect(vm, rb"password: ", "password:")
            send(vm, "live")
            expect(vm, rb"\[STSH\] ready", "[STSH] ready")
            expect(vm, PROMPT, "initial shell prompt")

            send(vm, "vigictl status && echo ok")
            reply = expect(vm, PROMPT, "shell prompt after vigictl status")
            # Restarts are diagnostic only; the next usable login is the test.
            pid, restarts = getty_status(reply)
            print(f"login {number}: getty Running pid={pid} restarts={restarts}", flush=True)
            if number <= exits:
                if failed_command:
                    # Plain exit must propagate the failing command status.
                    send(vm, "false")
                    expect(vm, PROMPT, "prompt after false")
                    send(vm, "exit")
                else:
                    send(vm, "exit 0")
        except (RuntimeError, OSError) as error:
            raise RuntimeError(f"login {number} after {number - 1} exits: {error}") from None


def run(args):
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        log = work / "console.log"
        options = ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]
        try:
            with qemu(work, "console", options) as vm:
                exercise(vm, args.exits, args.failed_command)
            check_log(log.read_bytes())
        finally:
            if args.captures and log.exists():
                with tempfile.NamedTemporaryFile(dir=args.captures, prefix="console-logins-",
                                                 suffix=".log", delete=False) as capture:
                    capture.write(log.read_bytes())
                print(f"serial log: {capture.name}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--exits", type=int, default=12, help="normal exits before the final login (default: 12)")
    parser.add_argument("--failed-command", action="store_true", help="use false then plain exit, not exit 0")
    parser.add_argument("--captures", type=Path, help="save a unique serial log here on pass or failure")
    args = parser.parse_args()
    if not args.iso.is_file():
        parser.error("expected a live server ISO")
    if args.exits < 0:
        parser.error("--exits cannot be negative")
    try:
        run(args)
    except (RuntimeError, OSError, subprocess.TimeoutExpired) as error:
        raise SystemExit(f"console logins: FAIL: {error}")
    print(f"console logins: PASS: {args.exits} exits, {args.exits + 1} usable logins")
