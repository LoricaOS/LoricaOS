#!/usr/bin/env python3
"""Diskless wait-order, login scope and negative controls.

Default: matching autologin development desktop. --unfinished and
--foreground require cancellation without a panel restart.
--wave3-survivor reproduces the old bug on preserved media.
--console needs the matching server. --no-abi needs new Vigil on the
preserved kernel in a disposable server. --display-loss needs the disposable
session-loss-probe build, not a candidate. --broken-display needs
a separate image whose /bin/lumen is a zero-exit stub.
--app-probe needs windowprobe, a status-1 Calculator and no Editor binary.
--trace-adoption needs Vigil built with VIGIL_TRACE_UNMANAGED_WAITS.
--detached needs that trace plus the disposable scopeprobe app.
"""
import argparse
from collections import Counter
from pathlib import Path
import re
import runpy
import shutil
import tempfile
import time

from job_control import interrupt, ready_pid
from qemu_guest import qemu


desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop-accounts.py")))
console = runpy.run_path(str(Path(__file__).with_name("test-console-logins.py")))
START = rb"\[LUMEN\] spawned=([a-z0-9-]+) pid=(\d+) attempt=(\d+)"
FRAME = rb"\[LUMEN\] first frame attempt=(\d+) gid=(\d+)"
WAIT = rb"\[LUMEN\] reaped pid=(\d+) attempt=(\d+)"
OPEN = rb"\[FILES\] open=[^\r\n]+ (editor|terminal)_pid=(\d+) attempt=(\d+)"
FILES_WAIT = rb"\[FILES\] reaped pid=(\d+) attempt=(\d+)"


def evidence(log):
    """One Lumen, one Files producer. No attribution after adoption."""
    launched = re.findall(START, log)
    frames = re.findall(FRAME, log)
    waited = re.findall(WAIT, log)
    opened = re.findall(OPEN, log)
    if ([name for name, _, _ in launched] != [b"filemanager", b"terminal", b"calculator"]
            or len({a for _, _, a in launched}) != len(launched)
            or len({gid for _, gid in frames}) != len(launched)
            or Counter(a for a, _ in frames) != Counter(a for _, _, a in launched)
            or Counter(waited) != Counter((pid, a) for _, pid, a in launched)):
        raise RuntimeError("missing, duplicate or misattributed Lumen frame/wait")
    for name, pid, attempt in launched:
        spawn = log.index(b"[LUMEN] spawned=" + name + b" pid=" + pid + b" attempt=" + attempt)
        frame = log.index(b"first frame attempt=" + attempt + b" ")
        wait = log.index(b"[LUMEN] reaped pid=" + pid + b" attempt=" + attempt)
        if not spawn < frame < wait:
            raise RuntimeError("wait and first frame out of order")
    shells = re.findall(rb"\[TERM\] shell reaped pid=(\d+)", log)
    if ([name for name, _, _ in opened] != [b"terminal", b"editor"]
            or len({attempt for _, _, attempt in opened}) != 2
            or re.findall(FILES_WAIT, log) != [opened[0][1:]]
            or len(shells) != 2 or len(set(shells)) != 2
            or log.count(b"[LUMEN] quick shell reaped") != 1
            or log.count(b"[LUMEN] direct children drained") != 1
            or b"unresolved" in log or b"VIGIL-ERROR" in log):
        raise RuntimeError("incorrect Files/PTY ownership or incomplete handoff")
    milestones = (b"[FILES] reaped", b"[FILES] exit", b"[EDIT] saved", b"[EDIT] exit",
                  b"[LUMEN] direct children drained", b"[BASTION] session ended")
    offsets = [log.find(marker) for marker in milestones]
    if -1 in offsets or offsets != sorted(offsets):
        raise RuntimeError("expected child-first Terminal and parent-first Editor")


def scope_evidence(log, service, prompt, count=1):
    """No duplicate generations, premature prompts or silent scope errors."""
    tag = b"[VIGIL] " + service + b" scope drained generation="
    events = list(re.finditer(re.escape(tag) + rb"([1-9]\d*)\r?\n", log))
    prompts = [m.start() for m in re.finditer(re.escape(prompt), log)]
    generations = [int(m[1]) for m in events]
    if (len(events) != count or len(prompts) != count + 1
            or sorted(set(generations)) != generations
            or any(not prompts[i] < event.start() < prompts[i+1]
                   for i, event in enumerate(events))
            or b"login scope" in log or b"PANIC" in log):
        raise RuntimeError(f"expected one final scope drain before each {service!r} replacement")


def detached_evidence(log):
    scope_evidence(log, b"bastion", b"[BASTION] greeter ready")
    pids = re.findall(rb"\[DETACHED\] adopted pid=(\d+)\r?\n", log)
    if len(pids) != 1 or int(pids[0]) <= 1:
        raise RuntimeError("no unique adopted helper")
    pid = pids[0]
    markers = (rb"\[DETACHED\] adopted pid=" + pid + rb"\r?\n",
               rb"\[LUMEN\] direct children drained", rb"\[BASTION\] session ended",
               rb"\[DETACHED\] TERM pid=" + pid + rb"\r?\n",
               rb"\[SIGNAL\] pid=" + pid + rb" /apps/scopeprobe/scopeprobe killed by signal 9\r?\n",
               rb"\[WAIT-PROBE\] reaped pid=" + pid + rb"\r?\n",
               rb"\[VIGIL\] bastion scope drained generation=")
    matches = [list(re.finditer(marker, log)) for marker in markers]
    if (any(len(hits) != 1 for hits in matches)
            or any(a[0].end() > b[0].start() for a, b in zip(matches, matches[1:]))
            or b"[DETACHED] survived" in log or b"unresolved" in log or b"VIGIL-ERROR" in log):
        raise RuntimeError("expected TERM, KILL and exactly one final adopted wait before turnover")


def host_check():
    from unittest import TestCase
    from unittest.mock import Mock, patch
    from qemu_guest import Guest

    # An earlier foreground job's SIGINT must not satisfy a new probe.
    test = TestCase()
    with tempfile.TemporaryDirectory() as tmp:
        log = Path(tmp) / "serial.log"
        vm = Guest(None, log, None)
        def type_keys(*codes):
            with log.open("ab") as f:
                f.write(b"fresh" if codes == ("ret",) else b"old")
        vm.keys = type_keys
        boundary = vm.line("sleep 30")
        test.assertEqual(log.read_bytes()[boundary:], b"fresh")

    # A new HMP prompt alone doesn't mean QEMU accepted a keystroke.
    vm = Guest(None, None, None)
    echo = b"sendkey v 35\x1b[K\r\n"
    vm.command = Mock(side_effect=[echo + b"(qemu) ", echo + b"invalid parameter: v\r\n(qemu) "])
    with patch("qemu_guest.time.sleep"):
        vm.keys("v")
        with test.assertRaisesRegex(RuntimeError, "^QEMU reported a sendkey diagnostic$"):
            vm.keys("v")

    vm = Mock()
    vm.log.stat.return_value.st_size = 123
    vm.line.return_value = 123
    vm.log.read_bytes.return_value = b""
    vm.offset = 0
    def send(key):
        TestCase().assertEqual((key, vm.offset), ("ctrl-c", 123))
    vm.keys.side_effect = send
    with patch("job_control.time.sleep"), patch("builtins.print"):
        interrupt(vm, "fixture", "test -f started && sleep 30")
    vm.expect.assert_called_once_with("/bin/sleep killed by signal 2\r\n", 5)

    # A measured graphical PTY must not fall back to the startup delay.
    vm = Mock()
    old = b"before Enter\n"
    vm.line.return_value = len(old)
    vm.log.read_bytes.return_value = old + b"background only\n"
    witness = Mock(return_value=None)
    with patch("job_control.time.monotonic", side_effect=(0, 5)), patch("builtins.print"):
        with test.assertRaisesRegex(RuntimeError, "not sent"):
            interrupt(vm, "measured", "sleep 30", witness=witness)
    witness.assert_called_once_with(b"background only\n")
    vm.keys.assert_not_called()
    witness.return_value = b"104"
    vm.log.read_bytes.return_value = old + b"both jobs\n"
    with patch("job_control.time.sleep"), patch("builtins.print"):
        interrupt(vm, "measured", "sleep 30", witness=witness)
    witness.assert_called_with(b"both jobs\n")
    vm.keys.assert_called_once_with("ctrl-c")
    vm.expect.assert_called_once_with("[SIGNAL] pid=104 /bin/sleep killed by signal 2\r\n", 5)

    slept = b"[PROC] exec pid=28 ppid=4 /bin/sleep\r\n"
    cat = b"[PROC] exec pid=29 ppid=4 /bin/cat\r\n"
    test.assertIsNone(ready_pid(slept, True, False))
    test.assertIsNone(ready_pid(cat.replace(b"ppid=4", b"ppid=5") + slept, True, False))
    test.assertEqual(ready_pid(cat + slept, True, False), b"28")
    test.assertIsNone(ready_pid(b"\necho ready $$\r\n", False, True))
    test.assertEqual(ready_pid(b"\nready 56\r\n", False, True), b"56")
    vm = Mock()
    vm.log.stat.return_value.st_size = 0
    vm.line.return_value = 0
    vm.log.read_bytes.side_effect = (b"", b"\nready 56\r\n")
    with patch("job_control.time.sleep"), patch("builtins.print"):
        interrupt(vm, "console", "test $? = 130 && sleep 30 | cat", console=True)
    vm.line.assert_called_once_with("test $? = 130 && stsh -c 'echo ready $$ && read x' | cat")
    vm.expect.assert_called_once_with("[SIGNAL] pid=56 /bin/stsh killed by signal 2\r\n", 5)
    for stale in (slept + slept, slept + b"[PROC] exit pid=28 ppid=4 /bin/sleep\n"):
        with test.assertRaises(RuntimeError):
            ready_pid(stale, False, False)
    old = b"[CMDLINE] OK: quiet proc_trace\r\n" + slept
    fresh = slept.replace(b"pid=28", b"pid=128")
    vm = Mock()
    vm.line.return_value = len(old)
    vm.log.stat.return_value.st_size = len(old + fresh)
    vm.log.read_bytes.side_effect = (old, old, old + fresh)
    with patch("job_control.time.sleep"), patch("builtins.print"):
        interrupt(vm, "trace", "sleep 30")
    vm.expect.assert_called_once_with("[SIGNAL] pid=128 /bin/sleep killed by signal 2\r\n", 5)
    vm.keys.reset_mock()
    vm.log.read_bytes.side_effect = None
    vm.log.read_bytes.return_value = old
    with patch("job_control.time.monotonic", side_effect=(0, 31)), patch("builtins.print"):
        with test.assertRaisesRegex(RuntimeError, "not sent"):
            interrupt(vm, "trace", "sleep 30")
    vm.keys.assert_not_called()

    good = b"""[LUMEN] spawned=filemanager pid=10 attempt=1
[LUMEN] first frame attempt=1 gid=3
[FILES] open=/home/live terminal_pid=11 attempt=1
[TERM] shell reaped pid=12
[FILES] reaped pid=11 attempt=1
[FILES] open=/home/live/notes editor_pid=13 attempt=2
[FILES] exit
[LUMEN] reaped pid=10 attempt=1
[EDIT] saved /home/live/notes (1 lines)
[EDIT] exit
[LUMEN] spawned=terminal pid=14 attempt=2
[LUMEN] first frame attempt=2 gid=6
[LUMEN] spawned=calculator pid=16 attempt=3
[LUMEN] first frame attempt=3 gid=7
[LUMEN] reaped pid=16 attempt=3
[TERM] shell reaped pid=15
[LUMEN] quick shell reaped pid=17
[LUMEN] reaped pid=14 attempt=2
[LUMEN] direct children drained
[BASTION] session ended
"""
    evidence(good)
    for bad in (good.replace(b"first frame", b"not presented", 1),
                good.replace(b"[FILES] reaped", b"[LUMEN] reaped"),
                good.replace(b"gid=7", b"gid=3"), good.replace(b"pid=15", b"pid=12"),
                good + b"[LUMEN] reaped pid=10 attempt=1\n",
                good + b"[FILES] reaped pid=13 attempt=2\n", good + b"unresolved",
                good.replace(b"[EDIT] saved", b"[EDIT] cancelled")):
        with TestCase().assertRaises(RuntimeError):
            evidence(bad)
    prompt = b"[BASTION] greeter ready"
    drain = b"[VIGIL] bastion scope drained generation="
    ok = prompt + drain + b"1\n" + prompt + drain + b"2\r\n" + prompt
    scope_evidence(ok, b"bastion", prompt, 2)
    for bad in (ok.replace(b"2\r", b"1\r"), ok.replace(drain, b"", 1),
                ok.replace(prompt, b"", 1) + prompt, ok + b"login scope wait unresolved"):
        with TestCase().assertRaises(RuntimeError):
            scope_evidence(bad, b"bastion", prompt, 2)
    detached_log = b"""[BASTION] greeter ready
[DETACHED] adopted pid=15
[LUMEN] direct children drained
[BASTION] session ended
[DETACHED] TERM pid=15
[SIGNAL] pid=15 /apps/scopeprobe/scopeprobe killed by signal 9
[WAIT-PROBE] reaped pid=15
[VIGIL] bastion scope drained generation=4
[BASTION] greeter ready
"""
    detached_evidence(detached_log)
    for bad in (detached_log.replace(b"pid=15 /", b"pid=150 /"),
                detached_log.replace(b"TERM", b"missed"),
                detached_log.replace(b"reaped pid=15", b"reaped pid=150"),
                detached_log + b"[WAIT-PROBE] reaped pid=15\n"):
        with TestCase().assertRaises(RuntimeError):
            detached_evidence(bad)
    print("host check: rejected missing, repeated, early and misattributed waits (no guest)")


def launch(vm, name, tag):
    vm.offset = vm.log.stat().st_size
    vm.keys("alt-spc", ":" + name, "ret")
    vm.expect(f"[{tag}] connected", 12)
    time.sleep(.8)


def ownership(vm, trace=False):
    launch(vm, "files", "FILES")
    vm.keys("ctrl-t")
    vm.expect("[TERM] connected", 10)
    time.sleep(.8)
    vm.line("exit")
    vm.expect("[FILES] reaped", 8)
    time.sleep(.5)
    vm.keys("ctrl-e", ":notes", "ret")
    vm.expect("[EDIT] connected", 10)
    time.sleep(.6)
    vm.keys("alt-spc", ":files", "ret", "esc")
    vm.expect("[FILES] exit", 8)
    vm.expect("[LUMEN] reaped", 8)
    time.sleep(.5)
    vm.keys(":after", "ctrl-s")
    vm.expect("[EDIT] saved /home/live/notes", 8)
    vm.keys("esc")
    vm.expect("[EDIT] exit", 8)
    if trace:
        matches = [pid for app, pid, _ in re.findall(OPEN, vm.log.read_bytes()) if app == b"editor"]
        if len(matches) != 1:
            raise RuntimeError("expected one adopted Editor")
        vm.expect("[WAIT-PROBE] reaped pid=" + matches[0].decode(), 8)
    time.sleep(.5)
    launch(vm, "term", "TERM")
    launch(vm, "calc", "CALC")
    vm.keys("ctrl-alt-t")
    time.sleep(.9)
    vm.keys("ctrl-alt-t")
    time.sleep(.4)
    desktop["sign_out"](vm)
    vm.expect("[BASTION] greeter ready", 12)
    evidence(vm.log.read_bytes())
    if trace:
        if re.findall(rb"\[WAIT-PROBE\] reaped pid=(\d+)", vm.log.read_bytes()).count(matches[0]) != 1:
            raise RuntimeError("expected exactly one PID 1 wait for the orphan")
        print("PASS: PID 1 collected the orphaned Editor")
    print("PASS: parent-first Files, child-first Terminal, direct frames and waits through sign-out")


def wave3_survivor(vm):
    vm.keys("ctrl-alt-t")
    time.sleep(.9)
    vm.line("stsh -c 'sleep 15 && echo finished > oldjob' &")
    started = time.monotonic()
    time.sleep(.6)
    vm.keys("ctrl-alt-t", "ctrl-alt-q")
    vm.expect("[LUMEN] confirm sign-out", 8)
    vm.keys("tab", "ret")
    vm.expect("[LUMEN] terminal job wait unresolved", 8)
    vm.expect("[BASTION] desktop session failed", 8)
    vm.expect("[VIGIL-ERROR] bastion:", 8)
    vm.expect("[BASTION] greeter ready", 12)
    if b"[LUMEN] signed out" in vm.log.read_bytes() or b"[BASTION] session ended" in vm.log.read_bytes():
        raise RuntimeError("unresolved job was reported as clean turnover")
    vm.keys(":live", "tab", ":live", "ret")
    desktop["ready"](vm, vm.offset)
    time.sleep(.8)
    vm.keys("esc", "ctrl-alt-t")
    time.sleep(.9)
    interrupt(vm, "before completion", "test -f oldjob || sleep 30")
    time.sleep(max(0, started + 17 - time.monotonic()))
    interrupt(vm, "after completion", "test $(cat oldjob) = finished && sleep 30")
    print("REPRODUCED: unresolved turnover reported, but a background job survived into the new desktop")


def unfinished(vm, *, loss=False, foreground=False):
    if foreground:
        launch(vm, "term", "TERM")
    else:
        vm.keys("ctrl-alt-t")
        time.sleep(.9)
    for name in ("lumen-shell", "citadel-dock"):
        vm.line(f"vigictl status | grep {name} > {name}")
    # Don't infer a cancelled job from a missing file if it never started.
    command = "echo armed > started && sleep 15 && echo finished > oldjob"
    vm.line(command if foreground else f"stsh -c '{command}' &")
    started = time.monotonic()
    time.sleep(.6)
    if not foreground:
        interrupt(vm, "background job started", "test $(cat started) = armed && sleep 30")
        vm.keys("ctrl-alt-t")
    if loss:
        vm.keys("ctrl-alt-l")
        vm.expect("[BASTION] lock ready", 8)
        vm.expect("[LOSS-PROBE] exiting while locked", 8)
        vm.expect("[BASTION] desktop session failed", 8)
    else:
        vm.keys("ctrl-alt-q")
        vm.expect("[LUMEN] confirm sign-out", 8)
        vm.keys("ret")  # cancel
        time.sleep(.4)
        vm.keys("ctrl-alt-l")
        vm.expect("[BASTION] lock ready", 8)
        vm.keys(":live", "ret")
        vm.expect("[LUMEN] session resumed", 8)
        time.sleep(.4)
        vm.keys("ctrl-alt-q")
        vm.expect("[LUMEN] confirm sign-out", 8)
        vm.keys("tab", "ret")
        if foreground:
            vm.expect("[TERM] shell or job wait unresolved", 8)
        vm.expect("[LUMEN] terminal job wait unresolved", 8)
        vm.expect("[BASTION] reviewed logout needs scope drain", 8)
    vm.expect("[VIGIL] bastion scope drained generation=", 8)
    vm.expect("[BASTION] greeter ready", 12)
    log = vm.log.read_bytes()
    scope_evidence(log, b"bastion", b"[BASTION] greeter ready")
    if (b"[LUMEN] signed out" in log or b"[BASTION] session ended" in log
            or log.count(b"[VIGIL-ERROR]") != int(loss)
            or (loss and b"[VIGIL-ERROR] bastion: exited with status 1" not in log)):
        raise RuntimeError("unresolved direct wait or display failure misclassified")
    boundary = log.index(b"[LOSS-PROBE]" if loss else b"[LUMEN] session resumed")
    before_drain = log[boundary:log.index(b"[VIGIL] bastion scope drained")]
    if not re.search(rb"/bin/sleep killed by signal (15|9)\r?\n", before_drain):
        raise RuntimeError("missing cancellation of the armed sleep before the final drain")
    vm.keys(":live", "tab", ":live", "ret")
    desktop["ready"](vm, vm.offset)
    time.sleep(.8)
    vm.keys("esc", "ctrl-alt-t")
    time.sleep(.9)
    if foreground:
        interrupt(vm, "foreground job started", "test $(cat started) = armed && sleep 30")
    time.sleep(max(0, started + 17 - time.monotonic()))
    interrupt(vm, "past original deadline", "test -f oldjob || sleep 30")
    for name in ("lumen-shell", "citadel-dock"):
        vm.line(f"vigictl status | grep {name} > next")
        interrupt(vm, name, f"grep {name} next && diff {name} next && sleep 30")
    print("PASS: armed job cancelled, no late marker, unchanged panel PIDs and restart counts")


def detached(vm):
    vm.keys("alt-spc", ":scopeprobe", "ret")
    vm.expect("[DETACHED] adopted pid=", 8)
    time.sleep(.5)
    desktop["sign_out"](vm)
    vm.expect("[BASTION] greeter ready", 10)
    detached_evidence(vm.log.read_bytes())
    vm.keys(":live", "tab", ":live", "ret")
    desktop["ready"](vm, vm.offset)
    print("PASS: double fork, setsid, exec, adoption, TERM, KILL and final PID 1 wait")


def console_logout(vm):
    console["exercise"](vm, 0)
    vm.line("stsh -c 'echo armed > started && sleep 10 && echo finished > oldjob' &")
    started = time.monotonic()
    time.sleep(.5)
    console["send"](vm, "cat started")
    reply = console["expect"](vm, console["PROMPT"], "armed job")
    if b"armed" not in reply.splitlines():
        raise RuntimeError("console job never acknowledged startup")
    console["send"](vm, "exit")
    console["exercise"](vm, 0)
    time.sleep(max(0, started + 12 - time.monotonic()))
    console["send"](vm, "test -f oldjob || echo gone")
    reply = console["expect"](vm, console["PROMPT"], "late marker check")
    if b"gone" not in reply.splitlines():
        raise RuntimeError("background job survived console logout")
    log = vm.log.read_bytes()
    scope_evidence(log, b"getty", b"\nlogin: ")
    until_drain = log[:log.index(b"[VIGIL] getty scope drained")]
    if not re.search(rb"/bin/sleep killed by signal (15|9)\r?\n", until_drain):
        raise RuntimeError("missing cancellation of the console sleep before the drain")
    for name in (b"dhcp", b"sshd"):
        rows = re.findall(rb"\n" + name + rb"\s+Running\s+(\d+)\s+(\d+)\b", log)
        if len(rows) != 2 or rows[0] != rows[1] or not int(rows[0][0]):
            raise RuntimeError(f"boot service changed across logout: {name!r}")
    print("PASS: console job cancelled, no late marker, DHCP and SSH service rows unchanged")


def no_abi(vm):
    error = "[VIGIL-ERROR] getty: login scope fork failed (errno=38)"
    for attempt in range(6):
        vm.expect(error, 60 if not attempt else 16)
    time.sleep(11)
    log = vm.log.read_bytes()
    if (log.count(b"[VIGIL-ERROR] getty:") != 6 or b"login:" in log
            or b"[STSH] ready" in log or b"running" not in vm.command("info status")):
        raise RuntimeError("missing ABI did not fail closed with bounded retries")
    print("PASS: six ENOSYS failures, no unscoped login or seventh launch in 11 seconds")


def broken(vm):
    for i in range(6):
        if i:
            vm.expect("[BASTION] greeter ready", 25)
            vm.keys(":live", "tab", ":live", "ret")
        vm.expect("[VIGIL-ERROR] bastion: exited with status 1", 20)
    time.sleep(11)
    data = vm.log.read_bytes()
    if (data.count(b"[VIGIL-ERROR] bastion:") != 6 or data.count(b"autologin OK") != 1
            or data.count(b"greeter ready") != 6 or b"[LUMEN] ready" in data
            or b"session ended" in data or b"running" not in vm.command("info status")):
        raise RuntimeError("incorrect startup failure budget or false readiness")
    print("PASS: six startup failures, one autologin, no seventh attempt in 11 seconds")


def app_probe(vm):
    def screen(name):
        time.sleep(.7)
        vm.command(f"screendump {name}.ppm")
        raw = (vm.log.parent / f"{name}.ppm").read_bytes()
        magic, size, depth, pixels = raw.split(b"\n", 3)
        if (magic, size, depth) != (b"P6", b"1280 800", b"255") or len(pixels) != 1280*800*3:
            raise RuntimeError("expected the standard live display")
        return pixels[1280*200*3:1280*580*3]  # exclude the clock and dock

    vm.keys("alt-spc", ":windowprobe", "ret")
    vm.expect("[WINDOW-PROBE] created", 12)
    vm.expect("[LUMEN] first frame", 8)
    vm.expect("[WINDOW-PROBE] clean exit", 8)
    vm.expect("[LUMEN] reaped", 8)
    clean = screen("clean")
    for i in range(2):
        vm.keys("alt-spc", ":calc", "ret")
        vm.expect("[LUMEN] spawned=calculator", 10)
        vm.expect("[LUMEN] reaped", 8)
        error = screen("error" + str(i))
        if error == clean or (i and error == previous):
            raise RuntimeError("missing fresh failure presentation")
        previous = error
        vm.keys("ctrl-l" if i else "esc")
        if screen("clear" + str(i)) != clean:
            raise RuntimeError("app error window failed to dismiss")
    launch(vm, "files", "FILES")
    vm.keys("ctrl-e", ":note", "ret")
    vm.expect("[FILES] op=create path=/home/live/note", 8)
    vm.expect("[FILES] operation failed errno=", 8)
    screen("failed-open")
    data = vm.log.read_bytes()
    starts = re.findall(START, data)
    if ([s[0] for s in starts] != [b"windowprobe", b"calculator", b"calculator", b"filemanager"]
            or [a for a, _ in re.findall(FRAME, data)] != [starts[0][2], starts[3][2]]
            or re.findall(WAIT, data) != [s[1:] for s in starts[:3]]
            or b"editor_pid=" in data or b"LUMEN-ERROR" in data or b"VIGIL-ERROR" in data):
        raise RuntimeError("unexpected app-probe start, frame, wait or error log")
    print("PASS: delayed first frame, second window, clean wait, repeated failure and failed Files opener")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("iso", nargs="?", type=Path)
    cli.add_argument("--captures", type=Path)
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument("--host-check", action="store_true")
    scenarios = {
        "ownership": ownership,
        "unfinished": unfinished,
        "foreground": lambda vm: unfinished(vm, foreground=True),
        "wave3-survivor": wave3_survivor,
        "display-loss": lambda vm: unfinished(vm, loss=True),
        "detached": detached,
        "console": console_logout,
        "no-abi": no_abi,
        "broken-display": broken,
        "app-probe": app_probe,
        "trace-adoption": lambda vm: ownership(vm, trace=True),
    }
    for name in scenarios:
        mode.add_argument("--" + name, dest="scenario", action="store_const", const=name)
    cli.set_defaults(scenario="ownership")
    args = cli.parse_args()
    if args.host_check:
        if args.iso:
            cli.error("--host-check does not boot an ISO")
        host_check()
        return
    if not args.iso or not args.iso.is_file():
        cli.error("expected a development ISO")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        name = args.scenario
        try:
            with qemu(work, name, ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
                if name not in ("console", "no-abi"):
                    vm.expect("[BASTION] autologin OK", 60)
                    if name != "broken-display":
                        desktop["ready"](vm, vm.offset)
                        time.sleep(.8)
                        vm.keys("esc")
                scenarios[name](vm)
            if b"PANIC" in vm.log.read_bytes():
                raise RuntimeError("guest panic")
        finally:
            if args.captures:
                args.captures.mkdir(parents=True, exist_ok=True)
                for log in [*work.glob("*.log"), *work.glob("*.ppm")]:
                    shutil.copyfile(log, args.captures/log.name)


if __name__ == "__main__":
    main()
