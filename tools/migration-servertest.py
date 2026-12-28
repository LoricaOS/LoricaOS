#!/usr/bin/env python3
"""Exercise the disposable make migration-test guest; never attach a host disk or network.

Uses only the public live/live/administrator ISO credentials. Accounts created
below exist in the guest's RAM rootfs, not on the host or the input ISO.
"""

import argparse
import os
from pathlib import Path
import re
import select
import subprocess
import time

from boot_evidence import check_captest, check_cpptest, check_pollers


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("iso", type=Path)
parser.add_argument("--qemu", default="qemu-system-x86_64")
parser.add_argument("--log", type=Path, default=Path("build/migration-server-serial.log"))
args = parser.parse_args()
args.log.parent.mkdir(parents=True, exist_ok=True)

command = [
    args.qemu, "-machine", "pc", "-smp", "4", "-m", "2048M",
    "-cdrom", str(args.iso.resolve()), "-boot", "order=d",
    "-display", "none", "-vga", "std", "-nodefaults", "-no-reboot",
    "-monitor", "none",
    "-serial", "stdio",
    "-object", "rng-random,id=rng0,filename=/dev/urandom",
    "-device", "virtio-rng-pci,rng=rng0",
]
diagnostics = args.log.with_suffix(".qemu.log")
with diagnostics.open("wb") as errors, args.log.open("wb") as log:
    process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=errors, bufsize=0)
    pending = b""
    counter = 0
    try:
        def expect(pattern, timeout=45):
            global pending
            deadline = time.monotonic() + timeout
            while True:
                # Preserve lone carriage returns. A service can print a line
                # mid-command, immediately followed by a prompt redraw.
                normalized = pending.replace(b"\r\n", b"\n")
                if any(message in normalized for message in
                       (b"[VFORKSTRESS] FAIL", b"[PANIC]", b"Error relocating ",
                        b"Error loading shared library", b"EARLY FAULT")):
                    raise AssertionError(f"guest failure; see {args.log}")
                match = re.search(pattern, normalized)
                if match:
                    consumed = normalized[:match.end()]
                    pending = normalized[match.end():]
                    return match, consumed
                remaining = deadline - time.monotonic()
                if remaining <= 0 or not select.select([process.stdout], [], [], remaining)[0]:
                    raise TimeoutError(f"guest output {pattern!r}; see {args.log}")
                data = os.read(process.stdout.fileno(), 65536)
                if not data:
                    raise RuntimeError(f"guest serial closed; see {args.log}")
                log.write(data)
                log.flush()
                pending += data

        def send(text):
            # The guest's emulated UART has a small FIFO and no negotiated
            # flow control. Pace input like a terminal, not a bulk socket.
            # Faster rates intermittently lost bytes mid-line (the shell
            # then waits for the rest of a command that never arrives), so a
            # conservative, human-like rate is used here.
            for byte in text.encode():
                process.stdin.write(bytes((byte,)))
                time.sleep(0.04)

        def start(script):
            global counter
            counter += 1
            send(script + "\n")
            return counter

        def finish(number, expected=0, timeout=45):
            token = f"__LORICA_CHECK_{number}_STATUS_"
            # Wait for the shell to be ready again before typing the status
            # probe. Input sent while the shell is still starting a fresh
            # interpreter is intermittently dropped by the guest console, so
            # a fixed delay is not reliable.
            _, output = expect(prompt, timeout)
            send(f"echo {token}$?__\n")
            match, _ = expect(
                rb"(?:^|\n)" + token.encode() + rb"(\d+)__(?=\n)", timeout)
            status = int(match.group(1))
            if status != expected:
                raise AssertionError(f"guest command {number}: status {status}, "
                                     f"expected {expected}; see {args.log}")
            expect(prompt, timeout)
            return output

        def run(script, expected=0, timeout=45):
            return finish(start(script), expected, timeout)

        # Line editing redraws the same prompt with a carriage return for
        # every keypress. Only a newline introduces the next command prompt.
        prompt = rb"\n[a-z0-9_-]+@loricaos:~[#$] "

        def login(username, password, *, check_spawn=False):
            _, boot = expect(rb"(?:^|\n)login: ")
            if check_spawn:
                # Vigil runs this once. It can finish on either side of getty.
                marker = rb"\[VFORKSTRESS\] OK 400/400\n"
                if not re.search(marker, boot):
                    _, more = expect(marker, timeout=90)
                    boot += more
                records = re.findall(rb"\[VFORKSTRESS\] ([^\n]*)\n", boot)
                if records != [b"start", b"spawn regressions OK (ENOENT/ENOCAP/exit127/reaped)",
                               b"OK 400/400"]:
                    raise AssertionError(f"wrong spawn results {records!r}")
                print("PASS real musl spawn failure/success reporting", flush=True)
            send(username + "\n")
            expect(rb"password: ?")
            send(password + "\n")
            expect(rb"\[STSH\] ready")
            expect(prompt)

        login("live", "live", check_spawn=True)
        if b"\nlive\n" not in run("whoami"):
            raise AssertionError("wrong live identity")
        print("PASS live login and checked identity transition", flush=True)
        check_cpptest(run("/bin/cpptest").decode(errors="replace"))
        print("PASS C++ vector, virtual dispatch, exception and arithmetic", flush=True)
        check_pollers(run("/bin/poll-test pipes").decode(errors="replace"))
        print("PASS both concurrent pipe pollers received their own byte", flush=True)
        if b"\n1\n" not in run("cat /etc/aegis/configured"):
            raise AssertionError("x86 setup marker missing or incomplete")
        if b"\n1\n" not in run("cat /run/vigil.pid"):
            raise AssertionError("Vigil did not publish control readiness")
        if b"\nlorica\n" not in run("hostname"):
            raise AssertionError("hostname did not match the name set by init")
        for cmd in ("ip link set lo down", "ifconfig lo down"):
            if b"usage:" not in run(cmd, expected=2):
                raise AssertionError(f"{cmd} failed without a usage error")
        run("set -Z", expected=2)
        print("PASS setup marker, Vigil readiness, hostname and rejected commands", flush=True)
        check_captest(run("/bin/captest").decode(errors="replace"))
        print("PASS all baseline decisions after interactive login", flush=True)
        run("test -d /apps")
        # Absent: the coreutils `test` here does not implement `! expr`, so
        # assert the positive form fails rather than negating it.
        run("test -e /apps/gui-installer", expected=1)
        run("mkdir /apps/gui-installer", expected=1)
        run("test -e /apps/gui-installer", expected=1)
        print("PASS baseline user cannot plant an administrative target",
              flush=True)
        run("echo payload >/tmp/r")
        if b"\npayload\n" not in run("cat </tmp/r"):
            raise AssertionError("redirect-out then read-in failed")
        if b"\npayload\n" not in run("cat </tmp/r | grep payload"):
            raise AssertionError("pipeline did not pass data")
        # Command substitution and a shell function defined earlier in the
        # session must both survive into the fresh interpreter. The
        # assignment itself prints nothing; the echo below is the assertion.
        run("x=local")
        run('f() { echo "$x:$1"; }')
        run("value=$(f parameter)")
        if b"\nlocal:parameter\n" not in run('echo "$value"'):
            raise AssertionError("captured value lost across substitution")
        if b"\nSUBSHELL_OK\n" not in run("( echo SUBSHELL_OK )"):
            raise AssertionError("subshell did not execute")
        output = run("/bin/stsh -c 'echo(){ /bin/echo X;}; command echo Y'")
        if b"\nY\n" not in output:
            raise AssertionError("command did not bypass the function")
        # Send real newlines inside the single-quoted -c argument.
        if b"\nheredoc-ok\n" not in run(
                "/bin/stsh -c 'cat <<EOF\nheredoc-ok\nEOF'"):
            raise AssertionError("heredoc body not delivered")
        print("PASS redirections, pipelines, stateful capture, subshell and heredoc",
              flush=True)

        number = start("admin herald list")
        expect(rb"admin password: ?")
        send("deliberately-wrong-live-iso-password\n")
        if b"admin authentication failed" not in finish(number, expected=1):
            raise AssertionError("wrong credential did not fail authentication")
        number = start("admin herald list")
        expect(rb"admin password: ?")
        send("administrator\n")
        finish(number)
        check_captest(run("/bin/captest").decode(errors="replace"))
        print("PASS failed and successful admin commands, shell remains unelevated", flush=True)

        def add_user(name):
            number = start(f"useradd {name}")
            expect(rb"admin password: ?")
            send("administrator\n")
            expect(rb"New password: ?")
            send("mtestpw\n")
            expect(rb"Retype password: ?")
            send("mtestpw\n")
            result = finish(number)
            if not re.search(rb"created '" + name.encode() + rb"' \(uid [1-9][0-9]*\) with home", result):
                raise AssertionError("expected a nonzero account with a home directory")

        add_user("muser")
        print("PASS nonzero account creation", flush=True)
        send("exit\n")
        login("muser", "mtestpw")
        # The shipped coreutils has whoami but no id. Check the resolved
        # identity and read back the file using the new user's own session.
        if b"\nmuser\n" not in run("whoami"):
            raise AssertionError("wrong secondary identity")
        run('echo owned >"$HOME/owned"')
        if b"\nowned\n" not in run('cat "$HOME/owned"'):
            raise AssertionError("secondary home write did not persist")
        add_user("muser2")
        print("PASS secondary-user login, home write and explicit administrative provisioning",
              flush=True)
        print(f"Migration live-ISO checks passed; serial log: {args.log}", flush=True)
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
