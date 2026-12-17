#!/usr/bin/env python3
"""14.3C5–C7: local window actions on the diskless actions.iso only."""
import argparse
from pathlib import Path
import re
import runpy
import shutil
import tempfile
import time
from unittest import TestCase

from qemu_guest import qemu


TOOLS = Path(__file__).resolve().parent
lifetime = runpy.run_path(str(TOOLS / "test-session-lifetime.py"))
Desktop = runpy.run_path(str(TOOLS / "test-desktop.py"))["Desktop"]
desktop = lifetime["desktop"]
PROMPT = "[LUMEN] confirm force-quit"
WITHDRAW = "[LUMEN] withdrawn force-quit"


def evidence(log):
    """A request, an exact target's signal death and its real wait must agree."""
    starts = re.findall(lifetime["START"], log)
    frames = re.findall(lifetime["FRAME"], log)
    if ([name for name, _, _ in starts] != [b"actionprobe"] * 3 or
            [a for _, _, a in starts] != [b"1", b"2", b"3"] or
            len({pid for _, pid, _ in starts}) != 3 or
            [a for a, _ in frames] != [b"1", b"2", b"3"] or
            len({gid for _, gid in frames}) != 3):
        raise RuntimeError("expected three independent painted launches")
    first, target, last = [s[1] for s in starts]
    waits = re.findall(lifetime["WAIT"], log)
    if waits != [(target, b"2"), (first, b"1"), (last, b"3")]:
        raise RuntimeError(f"wrong child, missing or duplicate wait: {waits}")
    if (re.findall(rb"\[SIGNAL\] pid=(\d+) (\S+) killed by signal (\d+)", log)
            != [(target, b"/apps/actionprobe/actionprobe", b"9")] or
            re.findall(rb"\[LUMEN\] force requested attempt=(\d+)", log) != [b"2"] or
            re.findall(rb"\[LUMEN\] forced exit attempt=(\d+)", log) != [b"2"]):
        raise RuntimeError("expected one force request, signal and matching terminal status")
    if (log.count(PROMPT.encode()) != 4 or log.count(WITHDRAW.encode()) != 2 or
            log.count(b"[LUMEN] cancelled force-quit") != 1 or
            log.count(b"[LUMEN] ready") != 1 or log.count(b"[LUMEN] signed out") != 1 or
            any(x in log for x in (b"PANIC", b"unresolved", b"VIGIL-ERROR", b"LUMEN-ERROR",
                                   b"[BASTION] sign-in declined"))):
        raise RuntimeError("unexpected confirmation, desktop failure or incomplete logout")

    def handoff(sender, receiver):
        # The pipe write precedes both diagnostics. Require exactly one
        # of each in this phase, without imposing cross-process log order.
        if log.count(sender) != 1 or log.count(receiver) != 1:
            raise RuntimeError("missing or duplicate lock handoff")
        return sorted((sender, receiver), key=log.index)

    pos = 0
    for text in (b"pid=" + first + b" cancelled window=1 open=2 edits=ab",
                 b"pid=" + first + b" closed window=1 open=1",
                 b"pid=" + target + b" recovered", PROMPT.encode(), WITHDRAW.encode(),
                 PROMPT.encode(), WITHDRAW.encode(),
                 b"pid=" + target + b" replaced", b"pid=" + target + b" stalled",
                 *handoff(b"[LUMEN] lock requested", b"[BASTION] lock ready"),
                 *handoff(b"[BASTION] unlocked", b"[LUMEN] session resumed"),
                 PROMPT.encode(), b"[LUMEN] cancelled force-quit", PROMPT.encode(),
                 b"[LUMEN] force requested attempt=2", b"[LUMEN] forced exit attempt=2",
                 b"[LUMEN] reaped pid=" + target + b" attempt=2",
                 b"pid=" + first + b" pong window=0 open=1", b"pid=" + first + b" exit",
                 b"[LUMEN] quit attempt=3 windows=2", b"pid=" + last + b" exit",
                 b"[LUMEN] signed out", b"[VIGIL] bastion scope drained generation=",
                 b"[BASTION] greeter ready"):
        at = log.find(text, pos)
        if at < 0:
            raise RuntimeError(f"missing or stale {text!r}")
        pos = at + len(text)


def start(vm):
    vm.expect("[BASTION] autologin OK", 60)
    desktop["ready"](vm, vm.offset)
    time.sleep(.8)
    vm.keys("esc")


def launch(vm, attempt):
    offset = vm.offset = vm.log.stat().st_size
    vm.keys("alt-spc", ":actionprobe", "ret")
    vm.expect("[ACTION] pid=", 12)
    vm.expect("ready window=1 open=2 edits=--", 8)
    vm.offset = offset
    vm.expect(f"[LUMEN] first frame attempt={attempt} ", 8)
    time.sleep(.6)


def exercise(vm, captures):
    ui = Desktop(vm, captures)
    start(vm)

    def key(code, reply, timeout=8):
        vm.offset = vm.log.stat().st_size
        vm.keys(code)
        vm.expect(reply, timeout)

    def quiet(seconds):
        start = vm.log.stat().st_size
        time.sleep(seconds)
        if PROMPT.encode() in vm.log.read_bytes()[start:]:
            raise RuntimeError("unexpected escalation")

    def request():
        key("alt-q", "[LUMEN] quit attempt=2 windows=2")

    def confirm():
        start = time.monotonic()
        request()
        vm.expect(PROMPT, 12)
        if time.monotonic() - start < 4.5:
            raise RuntimeError("lost the cooperative grace period")

    launch(vm, 1)
    key("d", "edited window=1 open=2 edits=ab")
    time.sleep(.5)
    key("alt-q", "review window=1 open=2 edits=ab")
    quiet(5.5)  # no timeout on a person's review
    key("esc", "cancelled window=1 open=2 edits=ab")
    key("p", "pong window=1 open=2 edits=ab")
    key("c", "edited window=1 open=2 edits=--")
    time.sleep(.5)
    key("alt-w", "closed window=1 open=1")
    time.sleep(.5)
    key("p", "pong window=0 open=1")
    launch(vm, 2)
    key("s", "armed window=1")
    request()
    vm.expect(" recovered window=0", 5)
    quiet(5)
    key("r", "armed window=1")
    confirm()
    vm.keys("tab")
    time.sleep(.4)
    ui.screen("recovery-selected")
    vm.expect(WITHDRAW, 8)
    key("p", "pong window=1 open=2")
    key("x", "armed window=1")
    confirm()
    vm.keys("tab")
    vm.expect(WITHDRAW, 8)
    vm.expect(" replaced window=1", 8)
    time.sleep(.6)
    key("p", "pong window=1 open=2")
    key("h", "armed window=1")
    request()
    vm.expect(" stalled window=0", 5)
    key("ctrl-alt-l", "[BASTION] lock ready")
    quiet(5.5)
    vm.keys(":live", "ret")
    vm.expect("[LUMEN] session resumed", 10)
    quiet(1)
    confirm()
    time.sleep(.5)
    ui.screen("force-default")
    key("ret", "[LUMEN] cancelled force-quit")
    confirm()
    vm.keys("tab", "ret")
    vm.expect("[LUMEN] forced exit attempt=2", 10)
    vm.expect("[LUMEN] reaped pid=", 8)
    time.sleep(.7)
    ui.screen("survivor")
    key("p", "pong window=0 open=1")
    key("alt-q", "[LUMEN] reaped pid=")
    time.sleep(.5)
    launch(vm, 3)
    key("alt-q", "[LUMEN] reaped pid=")
    time.sleep(.5)
    desktop["sign_out"](vm)
    vm.expect("[BASTION] greeter ready", 15)


def capacity(vm, captures):
    """Two panels and six two-window clients fill Lumen's eight connections."""
    start(vm)
    for attempt in range(1, 7):
        launch(vm, attempt)
    vm.offset = vm.log.stat().st_size
    vm.keys("alt-spc", ":actionprobe", "ret")
    vm.expect("version=2 status=2", 8)
    vm.expect("[LUMEN] reaped pid=", 8)
    time.sleep(.6)
    Desktop(vm, captures).screen("client-limit")
    vm.keys("esc")  # dismiss the failed start, not one of the six clients
    for attempt in (6, 8, 5, 4, 3, 2, 1):
        if attempt == 8:
            launch(vm, attempt)
        vm.offset = vm.log.stat().st_size
        vm.keys("p")
        vm.expect("pong window=1 open=2", 8)
        vm.keys("alt-q")
        vm.expect(f"[LUMEN] quit attempt={attempt} windows=2", 8)
        vm.expect("[LUMEN] reaped pid=", 8)
        time.sleep(.6)

    # A real Files opener belongs to Files, not the compositor. It must
    # remain usable after an unavailable Quit and support window Close.
    lifetime["launch"](vm, "files", "FILES")
    vm.keys("ctrl-e", ":note", "ret")
    vm.expect("[EDIT] connected", 8)
    time.sleep(.6)
    vm.keys("alt-q")
    vm.expect("[LUMEN] quit unavailable", 8)
    vm.keys(":saved", "ctrl-s")
    vm.expect("[EDIT] saved /home/live/note", 8)
    vm.keys("alt-w")
    vm.expect("[EDIT] exit", 8)
    vm.expect("[FILES] reaped pid=", 8)
    time.sleep(.5)
    vm.keys("alt-q")
    vm.expect("[LUMEN] reaped pid=", 8)
    desktop["sign_out"](vm)
    vm.expect("[BASTION] greeter ready", 15)


def capacity_evidence(log):
    lifetime["scope_evidence"](log, b"bastion", b"[BASTION] greeter ready")
    launches = list(re.finditer(lifetime["START"], log))
    starts = [m.groups() for m in launches]
    frames = re.findall(lifetime["FRAME"], log)
    if ([name for name, _, _ in starts] != [b"actionprobe"]*8 + [b"filemanager"]
            or [int(a) for _, _, a in starts] != list(range(1, 10))
            or len({pid for _, pid, _ in starts}) != 9
            or [int(a) for a, _ in frames] != [1, 2, 3, 4, 5, 6, 8, 9]
            or len({gid for _, gid in frames}) != 8):
        raise RuntimeError("expected exactly one rejected seventh client, then reuse")
    order = (6, 8, 5, 4, 3, 2, 1)
    waits = list(re.finditer(lifetime["WAIT"], log))
    if [m.groups() for m in waits] != [starts[i-1][1:] for i in (7, *order, 9)]:
        raise RuntimeError("missing or misattributed wait at the client limit")
    # Six clients must still be open at refusal. Only the failed start
    # and the deliberately released sixth slot can precede launch eight.
    refusal = b"version=2 status=2"
    if (log.count(refusal) != 1 or
            not launches[6].end() < log.index(refusal) < waits[0].start() < waits[1].start()
            < launches[7].start() < waits[2].start()):
        raise RuntimeError("refusal or slot reuse outside the client limit")
    replies = re.findall(rb"\[ACTION\] pid=(\d+) pong window=1 open=2", log)
    exits = re.findall(rb"\[ACTION\] pid=(\d+) exit window=-1 open=0", log)
    opened = re.findall(lifetime["OPEN"], log)
    if (replies != [starts[i-1][1] for i in order] or exits != replies
            or len(opened) != 1 or opened[0][0] != b"editor"
            or opened[0][1] in {pid for _, pid, _ in starts}
            or re.findall(lifetime["FILES_WAIT"], log) != [opened[0][1:]]
            or log.count(b"[EDIT] saved /home/live/note") != 1
            or log.count(b"[LUMEN] quit unavailable") != 1
            or any(log.count(m) != 1 for m in (b"[SHELL] ready", b"[DOCK] ready",
                                                b"[LUMEN] ready", b"[LUMEN] signed out"))
            or any(m in log for m in (b"force-quit", b"[SIGNAL]", b"unresolved", b"VIGIL-ERROR"))):
        raise RuntimeError("a surviving client, Files child or panel did not complete normally")


def host_check():
    log = b"""[LUMEN] ready
[LUMEN] spawned=actionprobe pid=17 attempt=1
[LUMEN] first frame attempt=1 gid=3
[ACTION] pid=17 cancelled window=1 open=2 edits=ab
[ACTION] pid=17 closed window=1 open=1
[LUMEN] spawned=actionprobe pid=19 attempt=2
[LUMEN] first frame attempt=2 gid=5
[ACTION] pid=19 recovered
[LUMEN] confirm force-quit
[LUMEN] withdrawn force-quit
[LUMEN] confirm force-quit
[LUMEN] withdrawn force-quit
[ACTION] pid=19 replaced
[ACTION] pid=19 stalled
[LUMEN] lock requested
[BASTION] lock ready
[BASTION] unlocked
[LUMEN] session resumed
[LUMEN] confirm force-quit
[LUMEN] cancelled force-quit
[LUMEN] confirm force-quit
[LUMEN] force requested attempt=2
[SIGNAL] pid=19 /apps/actionprobe/actionprobe killed by signal 9
[LUMEN] forced exit attempt=2
[LUMEN] reaped pid=19 attempt=2
[ACTION] pid=17 pong window=0 open=1
[ACTION] pid=17 exit
[LUMEN] reaped pid=17 attempt=1
[LUMEN] spawned=actionprobe pid=23 attempt=3
[LUMEN] first frame attempt=3 gid=9
[LUMEN] quit attempt=3 windows=2
[ACTION] pid=23 exit
[LUMEN] reaped pid=23 attempt=3
[LUMEN] signed out
[VIGIL] bastion scope drained generation=1
[BASTION] greeter ready
"""
    evidence(log)
    unlocked, resumed = b"[BASTION] unlocked\n", b"[LUMEN] session resumed\n"
    evidence(log.replace(unlocked + resumed, resumed + unlocked))
    for bad in (log.replace(unlocked, b""), log.replace(resumed, unlocked),
                log.replace(unlocked, unlocked * 2),
                log.replace(b"[BASTION] lock ready\n" + unlocked, unlocked + b"[BASTION] lock ready\n"),
                log.replace(b"SIGNAL] pid=19", b"SIGNAL] pid=17"),
                log.replace(b"forced exit attempt=2", b"forced exit attempt=3"),
                log.replace(b"gid=9", b"gid=5"), log.replace(b"edits=ab", b"edits=--"),
                log + b"[LUMEN] reaped pid=19 attempt=2\n", log.replace(b" pong ", b" "),
                log.replace(b"withdrawn", b"cancelled"), log.replace(b"scope drained", b"")):
        with TestCase().assertRaises(RuntimeError):
            evidence(bad)

    rows = ["[BASTION] greeter ready", "[LUMEN] ready", "[SHELL] ready", "[DOCK] ready"]
    for i in range(1, 8):
        rows.append(f"[LUMEN] spawned=actionprobe pid={20+i} attempt={i}")
        if i != 7:
            rows.append(f"[LUMEN] first frame attempt={i} gid={2*i+1}")
    rows.extend(["[LUMEN-CLI] bad hello version=2 status=2", "[LUMEN] reaped pid=27 attempt=7"])
    for i in (6, 8, 5, 4, 3, 2, 1):
        if i == 8:
            rows.extend(["[LUMEN] spawned=actionprobe pid=28 attempt=8", "[LUMEN] first frame attempt=8 gid=16"])
        rows.extend([f"[ACTION] pid={20+i} pong window=1 open=2", f"[ACTION] pid={20+i} exit window=-1 open=0",
                     f"[LUMEN] reaped pid={20+i} attempt={i}"])
    rows.extend(["[LUMEN] spawned=filemanager pid=29 attempt=9", "[LUMEN] first frame attempt=9 gid=18",
                 "[FILES] open=/home/live/note editor_pid=30 attempt=1", "[LUMEN] quit unavailable",
                 "[EDIT] saved /home/live/note", "[FILES] reaped pid=30 attempt=1",
                 "[LUMEN] reaped pid=29 attempt=9", "[LUMEN] signed out",
                 "[VIGIL] bastion scope drained generation=1", "[BASTION] greeter ready"])
    full = "\n".join(rows).encode()
    capacity_evidence(full)
    for old, bad in ((b"status=2", b"status=0"), (b"quit unavailable", b"quit attempt=9"),
                     (b"reaped pid=27", b"reaped pid=28"), (b"pid=28 pong", b"pid=26 pong"),
                     (b"[FILES] reaped pid=30", b"[FILES] reaped pid=29")):
        with TestCase().assertRaises(RuntimeError):
            capacity_evidence(full.replace(old, bad))
    print("host check: wrong target, stale windows, lost edits, client limits and exact waits")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("iso", nargs="?", type=Path)
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument("--host-check", action="store_true")
    mode.add_argument("--capacity", action="store_true", help="concurrent client limit and Files opener")
    cli.add_argument("--captures", type=Path)
    args = cli.parse_args()
    if args.host_check:
        if args.iso:
            cli.error("--host-check does not boot an ISO")
        host_check()
    elif not args.iso or not args.iso.is_file():
        cli.error("expected actions.iso")
    else:
        if args.captures:
            args.captures.mkdir(parents=True, exist_ok=False)
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            name = "capacity" if args.capacity else "actions"
            try:
                with qemu(work, name, ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
                    (capacity if args.capacity else exercise)(vm, args.captures)
                (capacity_evidence if args.capacity else evidence)(vm.log.read_bytes())
            finally:
                log = work / (name + ".log")
                if args.captures and log.is_file():
                    shutil.copyfile(log, args.captures / log.name)
        if args.capacity:
            print("PASS: 6 clients, bounded refusal, slot reuse, exact waits, Files child window-only")
        else:
            print("PASS: dirty review, window close, slow/recovered/replaced, lock, cancel, exact force and survivor")
