#!/usr/bin/env python3
"""14.3D4: lose three real compositors in one boot, then sign out cleanly.

Only for the diskless session-probe ISO: LOSS_MATRIX Lumen, Vigil's
VIGIL_TRACE_UNMANAGED_WAITS and the existing Aegis proc_trace boot option.
No target disk, network, arbitrary process control or supplied credentials.
"""
import argparse
from pathlib import Path
import re
import runpy
import shutil
import tempfile
import time

from job_control import interrupt, TRACE
from qemu_guest import qemu


lifetime = runpy.run_path(str(Path(__file__).with_name("test-session-lifetime.py")))
desktop = lifetime["desktop"]
GREETER = b"[BASTION] greeter ready"
DRAIN = b"[VIGIL] bastion scope drained generation="
FAILURE = b"[VIGIL-ERROR] bastion: exited with status 1"
LOSS = b"[LOSS-PROBE] exiting "
STAGES = (b"before ready", b"during use", b"while locked")
LISTENER = b"[LUMEN-SRV] listening on /run/lumen.sock"
CALC = b"/apps/calculator/calculator"
PID = rb"[1-9]\d*"


def process_pattern(event, path, pid=PID):
    return rb"\[PROC\] %s pid=(%s) ppid=(%s) %s\r?\n" % (event, pid, PID, re.escape(path))


def one(log, pattern):
    hits = list(re.finditer(pattern, log))
    if len(hits) != 1:
        raise RuntimeError(f"expected one {pattern!r}, got {len(hits)}")
    return hits[0]


def process(log, event, path, *, parent=None, pid=PID):
    # Exits carry the last executable, not necessarily an exec of that
    # image. Bastion's forked startup sound can also exit as /bin/bastion.
    hit = one(log, process_pattern(event, path, pid))
    if parent and hit[2] != parent:
        raise RuntimeError(f"unexpected process identity: {hit[0]!r}")
    return hit


def ordered(log, *markers):
    pos = -1
    for marker in markers:
        if log.count(marker) != 1 or log.index(marker) <= pos:
            raise RuntimeError(f"missing, repeated or out-of-order {marker!r}")
        pos = log.index(marker)


def crash_children(log, stage, lumen):
    """The app and the Quick Terminal shell lost their direct waiter."""
    before, after = log.split(LOSS + stage)
    app = process(before, b"spawn", CALC, parent=lumen)[1]
    shell = process(before, b"spawn", b"/bin/stsh", parent=lumen)[1]
    job = process(before, b"exec", b"/bin/stsh", parent=shell)[1]
    sleep = process(before, b"exec", b"/bin/sleep", parent=job)[1]
    if len({app, shell, job, sleep, lumen}) != 5:
        raise RuntimeError("duplicate process in failed desktop")
    killed = one(after, rb"\[SIGNAL\] pid=" + sleep + rb" /bin/sleep killed by signal (15|9)\r?\n")
    for pid, path in ((app, CALC), (shell, b"/bin/stsh"), (job, b"/bin/stsh"), (sleep, b"/bin/sleep")):
        exited = process(after, b"exit", path, pid=pid)
        if exited.start() >= after.index(DRAIN) or (pid == sleep and exited.start() < killed.end()):
            raise RuntimeError("late exit or premature cancellation")
        # An intermediate shell can still wait for its own child. Do not
        # invent a PID 1 wait from a signal or the kernel's exit trace.
        wait = rb"\[WAIT-PROBE\] reaped pid=" + pid + rb"\r?\n"
        if pid in (app, shell) or exited[2] == b"1" or re.search(wait, log):
            reaped = one(log, wait)
            if not log.index(exited[0]) < reaped.start() < log.index(DRAIN):
                raise RuntimeError("adopted wait outside teardown")
    if re.search(lifetime["WAIT"], log) or b"quick shell reaped" in log:
        raise RuntimeError("failed compositor claimed a direct wait")


def evidence(log):
    lifetime["scope_evidence"](log, b"bastion", GREETER, 4)
    if (not TRACE.search(log) or log.count(LOSS) != 3 or log.count(b"autologin OK") != 1
            or log.count(b"[VIGIL-ERROR]") != 3 or log.count(FAILURE) != 3
            or any(m in log for m in (b"unresolved", b"display bind failed", b"listener failed",
                                      b"sign-in declined", b"session resumed", b"[BASTION] unlocked",
                                      b"reviewed logout", b"[DOCK] FAIL", b"giving up"))):
        raise RuntimeError("unexpected desktop or service failure")
    for panel in (b"/bin/lumen-shell", b"/bin/citadel-dock"):
        process(log, b"exec", panel, parent=b"1")
        if re.search(process_pattern(b"exit", panel), log):
            raise RuntimeError("boot panel exited")
    _, *sessions, _ = log.split(GREETER)
    if b"autologin OK" not in sessions[0]:
        raise RuntimeError("expected exactly one boot autologin")
    roots = re.findall(process_pattern(b"exec", b"/bin/bastion"), log)
    if len(roots) != 5 or len(set(roots)) != 5 or any(ppid != b"1" for _, ppid in roots):
        raise RuntimeError("expected five distinct supervised greeters")
    pids = set()
    for i, session in enumerate(sessions):
        root = roots[i][0]
        start = process(session, b"exec", b"/bin/lumen", parent=root)
        pid = start[1]
        pids.add(pid)
        exit_lumen = process(session, b"exit", b"/bin/lumen", parent=root, pid=pid)
        exit_root = process(session, b"exit", b"/bin/bastion", parent=b"1", pid=root)
        replacement = process(session, b"exec", b"/bin/bastion", parent=b"1", pid=roots[i+1][0])
        if i != 0:
            ordered(session, start[0], LISTENER, b"[LUMEN] ready", b"[LUMEN] spawned=calculator ",
                    b"[LUMEN] first frame attempt=1 ", exit_lumen[0])
            for marker in (b"[SHELL] ready", b"[DOCK] ready", b"[DOCK] layout=pinned"):
                ordered(session, b"[LUMEN] ready", marker, b"[LUMEN] spawned=calculator ")
            app = process(session, b"spawn", CALC, parent=pid)[1]
            if (re.findall(lifetime["START"], session) != [(b"calculator", app, b"1")]
                    or len(re.findall(lifetime["FRAME"], session)) != 1
                    or session.count(b"[CALC] connected") != 1):
                raise RuntimeError("missing Calculator or duplicate application")
        if i < 3:
            stage = STAGES[i]
            ordered(session, start[0], LISTENER, LOSS + stage, exit_lumen[0],
                    b"[BASTION] desktop session failed", exit_root[0], DRAIN, FAILURE, replacement[0])
            if i:
                crash_children(session, stage, pid)
            if i == 2:
                ordered(session, b"[BASTION] lock ready", LOSS + stage)
        else:
            shell = process(session, b"spawn", b"/bin/stsh", parent=pid)[1]
            shell_exit = process(session, b"exit", b"/bin/stsh", parent=pid, pid=shell)
            if (re.findall(lifetime["WAIT"], session) != [(app, b"1")]
                    or re.findall(rb"\[LUMEN\] quick shell reaped pid=(\d+)", session) != [shell]):
                raise RuntimeError("missing direct wait on final desktop")
            ordered(session, b"[CALC] exit", b"[LUMEN] reaped pid=", b"[LUMEN] confirm sign-out",
                    shell_exit[0], b"[LUMEN] quick shell reaped", b"[LUMEN] direct children drained",
                    b"[LUMEN] signed out", exit_lumen[0], b"[BASTION] session ended",
                    exit_root[0], DRAIN, replacement[0])
    for marker, count in ((LISTENER, 4), (b"[LUMEN] ready", 3), (b"[SHELL] ready", 3),
                          (b"[DOCK] ready", 3), (b"[BASTION] lock ready", 1),
                          (b"[BASTION] desktop session failed", 3), (b"[LUMEN] signed out", 1),
                          (b"[LUMEN] direct children drained", 1), (b"[BASTION] session ended", 1)):
        if log.count(marker) != count:
            raise RuntimeError(f"unexpected number of {marker!r}")
    if len(pids) != 4 or len(re.findall(process_pattern(b"exec", b"/bin/lumen"), log)) != 4:
        raise RuntimeError("extra or repeated display owner")


def recover(vm, stage, start):
    # Count dispatch, the locked probe's delay and retry backoff too.
    for marker in (LOSS + stage, b"[BASTION] desktop session failed", DRAIN, FAILURE, GREETER):
        left = 15 - (time.monotonic() - start)
        if left <= 0:
            raise RuntimeError("greeter recovery exceeded 15 seconds")
        vm.expect(marker.decode(), left)
    elapsed = time.monotonic() - start
    if elapsed > 15:
        raise RuntimeError("greeter recovery exceeded 15 seconds")
    print(f"{stage.decode()}: manual greeter in {elapsed:.2f}s", flush=True)
    vm.keys(":live", "tab", ":live")
    start = vm.log.stat().st_size
    vm.keys("ret")
    desktop["ready"](vm, start, 15)
    time.sleep(.8)
    vm.keys("esc")  # dismiss service history
    lifetime["launch"](vm, "calc", "CALC")


def exercise(vm):
    vm.expect("[BASTION] autologin OK", 60)
    recover(vm, STAGES[0], time.monotonic())
    for name, stage in zip(("use", "lock"), STAGES[1:]):
        vm.keys("ctrl-alt-t")
        time.sleep(.8)
        vm.offset = vm.log.stat().st_size
        vm.line(f"stsh -c 'echo armed > {name} && sleep 15 && echo late > {name}late' &")
        vm.expect(" /bin/sleep\r\n", 8)
        deadline = time.monotonic() + 17
        vm.keys("ctrl-alt-t")
        start = time.monotonic()
        if name == "lock":
            vm.keys("ctrl-alt-l")
            vm.expect("[BASTION] lock ready", 8)
        else:
            vm.keys("ctrl-g")
        recover(vm, stage, start)
    vm.keys("esc")
    vm.expect("[LUMEN] reaped pid=", 8)
    vm.keys("ctrl-alt-t")
    time.sleep(.8)
    interrupt(vm, "armed", "test $(cat use) = armed && test $(cat lock) = armed && sleep 30")
    time.sleep(max(0, deadline - time.monotonic()))
    interrupt(vm, "no delayed writes", "test -f uselate || test -f locklate || sleep 30")
    vm.keys("ctrl-alt-t")
    desktop["sign_out"](vm)
    vm.expect(GREETER.decode(), 10)


def host_check():
    from unittest import TestCase
    test = TestCase()
    sound = b"[PROC] exit pid=11 ppid=1 /bin/bastion\n"
    root = b"[PROC] exit pid=2 ppid=1 /bin/bastion\n"
    process(sound + root, b"exit", b"/bin/bastion", parent=b"1", pid=b"2")
    for bad in (sound, sound + root + root):
        with test.assertRaises(RuntimeError):
            process(bad, b"exit", b"/bin/bastion", parent=b"1", pid=b"2")
    log = b"""[PROC] spawn pid=5 ppid=4 /apps/calculator/calculator
[PROC] spawn pid=6 ppid=4 /bin/stsh
[PROC] exec pid=7 ppid=6 /bin/stsh
[PROC] exec pid=8 ppid=7 /bin/sleep
[LOSS-PROBE] exiting during use
[PROC] exit pid=5 ppid=1 /apps/calculator/calculator
[WAIT-PROBE] reaped pid=5
[PROC] exit pid=6 ppid=1 /bin/stsh
[WAIT-PROBE] reaped pid=6
[SIGNAL] pid=8 /bin/sleep killed by signal 15
[PROC] exit pid=8 ppid=7 /bin/sleep
[PROC] exit pid=7 ppid=1 /bin/stsh
[WAIT-PROBE] reaped pid=7
[VIGIL] bastion scope drained generation=1
"""
    crash_children(log, STAGES[1], b"4")
    for bad in (log.replace(b"reaped pid=5", b"reaped pid=50"),
                log.replace(b"ppid=6", b"ppid=3"), log.replace(b"signal 15", b"signal 2"),
                log.replace(b"exit pid=8", b"exit pid=9"), log + b"[WAIT-PROBE] reaped pid=6\n",
                log.replace(b"[WAIT-PROBE] reaped pid=7\n", b"") + b"[WAIT-PROBE] reaped pid=7\n"):
        with test.assertRaises(RuntimeError):
            crash_children(bad, STAGES[1], b"4")
    print("host check: rejected wrong parents, cancellation, late and duplicate waits (no VM)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", nargs="?", type=Path)
    parser.add_argument("--captures", type=Path)
    parser.add_argument("--host-check", action="store_true")
    args = parser.parse_args()
    if args.host_check and not args.iso:
        return host_check()
    if args.host_check or not args.iso or not args.iso.is_file():
        parser.error("provide a disposable session-probe ISO or --host-check")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        log = work / "desktop-recovery.log"
        try:
            with qemu(work, log.stem, ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
                exercise(vm)
            evidence(log.read_bytes())
        finally:
            if args.captures and log.exists():
                args.captures.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(log, args.captures / log.name)
    print("PASS: startup, active and locked loss, adopted waits, stable panels and clean fourth logout")


if __name__ == "__main__":
    main()
