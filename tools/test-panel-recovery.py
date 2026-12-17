#!/usr/bin/env python3
"""14.3D4: independent panel loss on the diskless handoff development desktop.

Restart each panel in use; stop each during lock and start it after unlock.
Use the unmodified autologin ISO for service control. --startup instead
needs a diskless session-probe ISO with just the named panel instrumented.
"""
import argparse
from contextlib import suppress
from pathlib import Path
import re
import runpy
import shutil
import tempfile
import time

from job_control import interrupt
from qemu_guest import qemu


Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]
lifetime = runpy.run_path(str(Path(__file__).with_name("test-session-lifetime.py")))
desktop = lifetime["desktop"]
PANELS = (("lumen-shell", "SHELL"), ("citadel-dock", "DOCK"))
GREETER = b"[BASTION] greeter ready"

# Quick Terminal doesn't echo to serial. Type this literal here-doc once;
# host fixtures exercise the same comparisons. Explicit restarts reset the
# counter; only Bastion's automatic replacement after logout increments it.
# Arguments: before, after, changed service, observed TERM pid, stopped file.
COMPARE = """\
before=$1
after=$2
changed=$3
killed=$4
stopped=$5
prior=.
seen=.
for s in lumen-shell citadel-dock bastion dhcp sshd chronos
do
  set -- $(grep $s $before)
  test "$*" = "$s Running $3 0 -" && test $3 -gt 1 || exit 1
  case $prior in *.$3.*) exit 1;; esac
  prior=$prior$3.
  old=$3
  op=-eq
  r=0
  if test $s = $changed
  then
    op=-ne
    if test $s = bastion
    then
      r=1
    else
      test $old = $killed || exit 1
    fi
  fi
  set -- $(grep $s $after)
  test "$*" = "$s Running $3 $r -" && test $3 -gt 1 && test $3 $op $old || exit 1
  case $seen in *.$3.*) exit 1;; esac
  seen=$seen$3.
done
if test -n "$stopped"
then
  set -- $(grep $changed $stopped)
  test "$*" = "$changed Stopped 0 0 -" || exit 1
fi
echo ok
"""


def prepare(vm):
    # Guest.line handles ordinary commands, but not upper case or quotes.
    codes = {" ": "spc", "$": "shift-4", "*": "shift-8", '"': "shift-apostrophe",
             "=": "equal", "-": "minus", ".": "dot", ";": "semicolon",
             "&": "shift-7", "|": "shift-backslash", "(": "shift-9", ")": "shift-0",
             "R": "shift-r", "S": "shift-s"}
    vm.line("cat <<end > panelcheck")
    for line in COMPARE.splitlines():
        vm.keys(*(codes.get(c, c) for c in line.strip()), "ret")
    vm.line("end")


def snapshot(ui, name, previous=None, service=None, pid=0, stopped=False):
    command = f"vigictl status > {name} && cat {name}"
    if previous:
        args = f"{previous} {name} {service} {pid}" + (f" {name}.off" if stopped else "")
        command += f" && test $(stsh panelcheck {args}) = ok"
    # Untraced media need extra time for the grep/test children. Traced
    # media wait for the conditional sleep's exec, not the delay.
    interrupt(ui.vm, name, command + " && sleep 30", settle=10 if previous else 3)
    ui.screen("panel-status-" + name)


def replacement(log, service, tag, locked):
    terms = list(re.finditer(rb"\[SIGNAL\] pid=(\d+) /bin/" + service.encode() +
                             rb" killed by signal 15\r?\n", log))
    ready = f"[{tag}] ready".encode()
    if (len(terms) != 1 or log.count(ready) != 1 or terms[0].end() > log.index(ready)
            or sum(log.count(f"[{t}] ready".encode()) for _, t in PANELS) != 1
            or b"[LUMEN] ready" in log or GREETER in log):
        raise RuntimeError(f"{service}: expected one independent replacement")
    if locked:
        lock = b"[BASTION] lock ready"
        resume = b"[LUMEN] session resumed"
        if (log.count(lock) != 1 or log.count(resume) != 1
                or not log.index(lock) < terms[0].start() < log.index(resume) < log.index(ready)):
            raise RuntimeError(f"{service}: loss was not inside lock or recovery preceded unlock")
    return terms[0][1].decode()


def replace(ui, service, tag, locked, name):
    vm = ui.vm
    start = vm.offset = vm.log.stat().st_size
    if locked:
        vm.line(f"stsh -c 'sleep 3 && vigictl stop {service}' &")
        time.sleep(.4)
        vm.keys("ctrl-alt-t", "ctrl-alt-l")
        vm.expect("[BASTION] lock ready", 8)
    else:
        vm.line("vigictl restart " + service)
    vm.expect(f"/bin/{service} killed by signal 15\r\n", 10)
    if locked:
        ui.screen("panel-" + name + "-locked")
        vm.offset = vm.log.stat().st_size
        vm.keys(":live", "ret")
        vm.expect("[LUMEN] session resumed", 10)
        time.sleep(.5)
        vm.keys("ctrl-alt-t")
        time.sleep(.6)
        vm.offset = vm.log.stat().st_size
        vm.line(f"vigictl status > {name}.off && vigictl start {service}")
    vm.expect(f"[{tag}] ready", 10)
    pid = replacement(vm.log.read_bytes()[start:], service, tag, locked)
    vm.keys("ctrl-alt-t")
    time.sleep(.6)
    return pid


def actions(ui, name):
    """Use the pinned live layout and Files' own acknowledgement, not dispatch."""
    vm = ui.vm
    vm.offset = vm.log.stat().st_size
    ui.click(700, 750)  # Calculator
    vm.expect("[LUMEN] spawned=calculator ", 8)
    vm.expect("[CALC] connected", 10)
    time.sleep(.6)
    vm.offset = vm.log.stat().st_size
    ui.click(580, 750)  # return to the existing Files window
    ui.file_action("panel-" + name)
    vm.keys(":new" + name, "ret")
    vm.expect(f"[FILES] op=mkdir path=/home/live/new{name}\r\n", 8)
    ui.click(700, 750)
    vm.offset = vm.log.stat().st_size
    vm.keys("esc")
    vm.expect("[CALC] exit", 8)
    vm.expect("[LUMEN] reaped pid=", 8)
    time.sleep(.5)
    vm.keys("ctrl-alt-t")
    time.sleep(.8)


def session_evidence(log, actions, losses, locks=None):
    """Attempts are local to one compositor. Keep Files and the PTY until logout."""
    if locks is None:
        locks = losses
    for marker, count in ((b"[LUMEN-SRV] listening on /run/lumen.sock", 1),
                          (b"[LUMEN] ready", 1), (b"[DOCK] layout=pinned", 1 + losses),
                          (b"[SHELL] ready", 1 + losses), (b"[DOCK] ready", 1 + losses),
                          (b"[BASTION] lock ready", locks), (b"[BASTION] unlocked", locks),
                          (b"[LUMEN] session resumed", locks), (b"[FILES] connected", 1),
                          (b"[CALC] connected", actions), (b"[CALC] exit", actions),
                          (b"[FILES] op=mkdir path=", actions)):
        if log.count(marker) != count:
            raise RuntimeError(f"expected {count} occurrences of {marker!r}")
    starts = list(re.finditer(lifetime["START"], log))
    frames = list(re.finditer(lifetime["FRAME"], log))
    waits = list(re.finditer(lifetime["WAIT"], log))
    if ([m[1] for m in starts] != [b"filemanager"] + [b"calculator"] * actions
            or not len(starts) == len(frames) == len(waits)
            or len({m[3] for m in starts}) != len(starts)
            or len({m[2] for m in frames}) != len(starts)):
        raise RuntimeError("expected one Files lifetime and a fresh Calculator frame/wait per action")
    # Files opens first but is deliberately left to close last.
    for i, (start, frame) in enumerate(zip(starts, frames)):
        wait = waits[i - 1]
        if (frame[1] != start[3] or wait.groups() != start.groups()[1:]
                or not start.end() <= frame.start() < wait.start()):
            raise RuntimeError("missing, early or misattributed application frame/wait")
    markers = (b"[LUMEN] confirm sign-out", b"[FILES] exit", b"[LUMEN] direct children drained",
               b"[LUMEN] signed out", b"[BASTION] session ended", b"[VIGIL] bastion scope drained")
    quick = list(re.finditer(rb"\[LUMEN\] quick shell reaped pid=(\d+)\r?\n", log))
    positions = [log.find(m) for m in markers]
    confirm, closed, drained = positions[:3]
    if (any(log.count(m) != 1 for m in markers) or positions != sorted(positions)
            or not waits[-2].start() < confirm < closed < waits[-1].start() < drained
            or len(quick) != 1 or quick[0][1] == starts[0][2]
            or not confirm < quick[0].start() < drained):
        raise RuntimeError("missing or premature application/Quick Terminal wait or logout boundary")


def sequence(pairs):
    # First cover both ordinary and locked loss, then scale only the
    # replacement count. Use unique paths even when the same panel returns.
    for i in range(pairs):
        locked = i == 1
        for service, tag in PANELS:
            suffix = str(i) if i >= 2 else ""
            yield service, tag, locked, ("lock" if locked else "use") + tag.lower() + suffix


def evidence(log, pairs=2):
    lifetime["scope_evidence"](log, b"bastion", GREETER, 2)
    boot, first, second, end = log.split(GREETER)
    if (log.count(b"autologin OK") != 1 or b"autologin OK" not in first
            or any(m in log for m in (b"VIGIL-ERROR", b"LUMEN-ERROR", b"unresolved",
                                       b"desktop session failed", b"display manager disconnected",
                                       b"[DOCK] FAIL", b"[PROBE] starting"))
            or any(m in boot or m in end for m in (b"[LUMEN-SRV] listening", b"[LUMEN] ready",
                                                   b"[SHELL] ready", b"[DOCK] ready"))):
        raise RuntimeError("unexpected service, display or session transition")
    session_evidence(first, 2*pairs, pairs, locks=2)
    session_evidence(second, 1, 0)
    paths = re.findall(rb"\[FILES\] op=mkdir path=/home/live/new([a-z0-9]+)\r?\n", first)
    terms = re.findall(rb"\[SIGNAL\] pid=(\d+) /bin/(lumen-shell|citadel-dock) killed by signal 15\r?\n", first)
    if (paths != [name.encode() for _, _, _, name in sequence(pairs)]
            or [s for _, s in terms] != [s.encode() for s, _, _, _ in sequence(pairs)]
            or len({pid for pid, _ in terms}) != 2*pairs):
        raise RuntimeError("stale panel PID or missing fresh action")


def exercise(ui, pairs=2):
    vm = ui.vm
    vm.expect("[BASTION] autologin OK", 60)
    previous = "base"
    for first in (True, False):
        if not first:
            vm.keys(":live", "tab", ":live")
            vm.offset = vm.log.stat().st_size
            vm.keys("ret")
        desktop["ready"](vm, vm.offset)
        time.sleep(.7)
        vm.keys("esc", "alt-spc", ":files", "ret")
        vm.expect("[FILES] connected", 12)
        time.sleep(.7)
        if first:
            vm.keys("ctrl-alt-t")
            time.sleep(.9)
            prepare(vm)
            snapshot(ui, previous)
            for n, (service, tag, locked, name) in enumerate(sequence(pairs), 1):
                pid = replace(ui, service, tag, locked, name)
                actions(ui, name)
                snapshot(ui, name, previous, service, pid, locked)
                previous = name
                print(f"replacement {n}/{2*pairs}: {service} old PID {pid}, action and service checks passed",
                      flush=True)
        else:
            actions(ui, "again")
            snapshot(ui, "again", previous, "bastion")
        vm.keys("ctrl-alt-t")
        time.sleep(.5)
        desktop["sign_out"](vm)
        vm.expect("[VIGIL] bastion scope drained generation=", 8)
        vm.expect(GREETER.decode(), 12)


def startup_evidence(log, service):
    lifetime["scope_evidence"](log, b"bastion", GREETER)
    failure = f"[VIGIL-ERROR] {service}: exited with status 97".encode()
    if (log.count(b"[VIGIL-ERROR]") != 1 or log.count(failure) != 1
            or log.count(b"[PANEL-PROBE]") != 1 or log.count(b"autologin OK") != 1
            or b"unresolved" in log or b"[DOCK] FAIL" in log):
        raise RuntimeError("unexpected startup failure or automatic restart")
    for name, tag in PANELS:
        path = rb" ppid=1 /bin/" + name.encode() + rb"\r?\n"
        starts = list(re.finditer(rb"\[PROC\] exec pid=([1-9]\d*)" + path, log))
        exits = list(re.finditer(rb"\[PROC\] exit pid=([1-9]\d*)" + path, log))
        crash = name == service
        if (len(starts) != 1 + crash or len(exits) != crash
                or starts[-1].end() > log.find(f"[{tag}] ready".encode())):
            raise RuntimeError(f"{name}: unexpected panel lifetime")
        if crash:
            pid = starts[0][1]
            marker = re.search(rb"\[PANEL-PROBE\] exiting before connect pid=" + pid + rb"\r?\n", log)
            if (not marker or exits[0][1] != pid or starts[1][1] == pid
                    or not starts[0].end() <= marker.start() < exits[0].start()
                    < log.index(failure) < starts[1].start()):
                raise RuntimeError("wrong panel exit or early replacement")
    session_evidence(log, 1, 0)


def startup(ui, service):
    vm = ui.vm
    vm.expect("[PANEL-PROBE] exiting before connect pid=", 60)
    # Other services and the greeter can start on either side of the fault.
    deadline = time.monotonic() + 15
    for marker in (f"[VIGIL-ERROR] {service}: exited with status 97",
                   "[LUMEN] ready", "[DOCK] ready", "[SHELL] ready",
                   f"[LUMEN-ERROR] Vigil: {service}: exited with status 97"):
        vm.offset = 0
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise RuntimeError(f"{service}: no complete desktop after 15 seconds")
        vm.expect(marker, remaining)
    time.sleep(.7)
    vm.keys("esc", "alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 10)
    time.sleep(.7)
    actions(ui, "startup" + dict(PANELS)[service].lower())
    vm.keys("ctrl-alt-t")
    desktop["sign_out"](vm)
    vm.expect(GREETER.decode(), 12)


def host_check():
    from subprocess import CalledProcessError, check_output
    from unittest import TestCase

    test = TestCase()
    plan = list(sequence(25))
    test.assertEqual(len(plan), 50)
    test.assertEqual(len({name for _, _, _, name in plan}), 50)
    test.assertEqual([s for s, _, locked, _ in plan if locked], [s for s, _ in PANELS])
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        before = "".join(f"{s}   Running   {pid}  0  -\n" for pid, s in enumerate(
            ("lumen-shell", "citadel-dock", "bastion", "dhcp", "sshd", "chronos"), 10))
        after = before.replace("10  0", "25  0")
        off = before.replace("Running   10", "Stopped   0")
        (root / "base").write_text(before)

        def check(rows, stopped=off, target="lumen-shell", pid="10"):
            (root / "new").write_text(rows)
            (root / "off").write_text(stopped)
            args = ["base", "new", target, pid] + (["off"] if stopped else [])
            return check_output(["sh", "-c", COMPARE, "panelcheck", *args], cwd=root, timeout=5)

        test.assertEqual(check(after), b"ok\n")
        test.assertEqual(check(before.replace("12  0", "23  1"), "", "bastion", "0"), b"ok\n")
        for bad in (before, after.replace("25  0", "25  1"), after.replace("25  0", "11  0"),
                    after.replace("11  0", "30  0"), after.replace("13  0", "13  1"),
                    after.replace("Running", "Retrying"), after.replace("25  0", "0  0"),
                    after + after.splitlines(True)[0], after.replace("citadel-dock", "missing")):
            with test.assertRaises(CalledProcessError):
                check(bad)
        with test.assertRaises(CalledProcessError):
            check(after, before)
        with test.assertRaises(CalledProcessError):
            check(after, pid="100")
    lock = b"[BASTION] lock ready\n"
    term = b"[SIGNAL] pid=10 /bin/lumen-shell killed by signal 15\r\n"
    resume = b"[LUMEN] session resumed\n"
    ready = b"[SHELL] ready\n"
    good = lock + term + resume + ready
    test.assertEqual(replacement(good, "lumen-shell", "SHELL", True), "10")
    for bad in (term + lock + resume + ready, lock + term + ready + resume, good + ready,
                good + b"[DOCK] ready\n", good.replace(term, b""), good.replace(ready, b"")):
        with test.assertRaises(RuntimeError):
            replacement(bad, "lumen-shell", "SHELL", True)
    session = b"""[LUMEN-SRV] listening on /run/lumen.sock fd=6
[LUMEN] ready
[SHELL] ready
[DOCK] layout=pinned
[DOCK] ready
[LUMEN] spawned=filemanager pid=17 attempt=1
[FILES] connected
[LUMEN] first frame attempt=1 gid=4
[LUMEN] spawned=calculator pid=19 attempt=2
[CALC] connected
[LUMEN] first frame attempt=2 gid=6
[FILES] op=mkdir path=/home/live/newagain
[CALC] exit
[LUMEN] reaped pid=19 attempt=2
[LUMEN] confirm sign-out
[LUMEN] quick shell reaped pid=18
[FILES] exit
[LUMEN] reaped pid=17 attempt=1
[LUMEN] direct children drained
[LUMEN] signed out
[BASTION] session ended
[VIGIL] bastion scope drained generation=2
"""
    session_evidence(session, 1, 0)
    fault = b"""[PROC] exec pid=10 ppid=1 /bin/lumen-shell
[PROC] exec pid=11 ppid=1 /bin/citadel-dock
[PANEL-PROBE] exiting before connect pid=10
[PROC] exit pid=10 ppid=1 /bin/lumen-shell
[VIGIL-ERROR] lumen-shell: exited with status 97
[BASTION] greeter ready
[BASTION] autologin OK for live
[PROC] exec pid=15 ppid=1 /bin/lumen-shell
""" + session + GREETER
    fault = fault.replace(b"\n", b"\r\n")
    startup_evidence(fault, "lumen-shell")
    for bad in (fault.replace(b"connect pid=10", b"connect pid=11"),
                fault.replace(b"status 97", b"status 0"), fault.replace(b"pid=15", b"pid=10"),
                fault + b"[PROC] exec pid=14 ppid=1 /bin/citadel-dock\r\n"):
        with test.assertRaises(RuntimeError):
            startup_evidence(bad, "lumen-shell")
    for bad in (session + ready, session + b"[LUMEN] ready\n",
                session.replace(b"first frame attempt=2", b"first frame attempt=1"),
                session.replace(b"reaped pid=17", b"reaped pid=19"),
                session.replace(b"quick shell reaped", b"missing"),
                session.replace(b"scope drained", b"missing"), GREETER):
        with test.assertRaises(RuntimeError):
            session_evidence(bad, 1, 0)
    print("host check: verified status comparisons, lock ordering and child/scope evidence (no guest)")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("iso", nargs="?", type=Path)
    modes = cli.add_mutually_exclusive_group()
    modes.add_argument("--host-check", action="store_true")
    modes.add_argument("--startup", choices=dict(PANELS), help="panel with one injected early exit")
    modes.add_argument("--pairs", type=int, help="replace both panels this many times (minimum/default 2)")
    cli.add_argument("--captures", type=Path, help="save serial log and PPM screenshots")
    args = cli.parse_args()
    if args.pairs is not None and args.pairs < 2:
        cli.error("need the active and locked replacement pairs")
    pairs = args.pairs or 2
    if args.host_check:
        if args.iso:
            cli.error("--host-check does not boot an ISO")
        host_check()
        return
    if not args.iso or not args.iso.is_file():
        cli.error("expected the handoff development desktop ISO")
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        log = work / (args.startup + "-startup.log" if args.startup else "panel-recovery.log")
        try:
            with qemu(work, log.stem, ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
                ui = Desktop(vm, args.captures)
                try:
                    if args.startup:
                        startup(ui, args.startup)
                    else:
                        exercise(ui, pairs)
                except Exception:
                    if args.captures:
                        with suppress(OSError, RuntimeError):
                            ui.screen("panel-failure")
                    raise
            if args.startup:
                startup_evidence(log.read_bytes(), args.startup)
                print(f"PASS: {args.startup} startup failure, one automatic replacement and clean logout")
                return
            evidence(log.read_bytes(), pairs)
        finally:
            if args.captures and log.is_file():
                shutil.copyfile(log, args.captures / log.name)
    print(f"PASS: {2*pairs} independent shell and dock replacements in use and across lock, "
          "fresh actions, stable services and two accounted logouts")


if __name__ == "__main__":
    main()
