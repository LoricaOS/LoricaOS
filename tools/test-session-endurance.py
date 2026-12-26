#!/usr/bin/env python3
"""14.3G1: alternate accounts and sign out every time on one installed desktop.

Use the matching login-scope development ISO (live autologin), Python 3.11+,
QEMU, OVMF, debugfs and e2fsck. Setup and useradd create disposable accounts;
no existing target disk, network, host accounts or supplied passwords.
"""
import argparse
from collections import deque
from contextlib import suppress
from functools import partial
import hashlib
import json
from pathlib import Path
import re
import runpy
import time

import session_metrics
from catalog_guest import file_bytes
from job_control import interrupt, wait_pid
from session_accounts import (PASSWORDS, PRIMARY, SECONDARY, check_boot, check_owner,
                              installed_primary, installer)


desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop-accounts.py")))
MOUNT = "[EXT2] OK: mounted vblk0p1"
GREETER = "[BASTION] greeter ready"
DELAY = 15


def visits(count):
    for n in range(1, count + 1):
        yield n, PRIMARY if n % 2 else SECONDARY


def screen(vm, args, name, *, retain=True):
    """Compare actual pixels, not just client connections or first-damage logs."""
    time.sleep(.55)
    path = vm.log.parent / "window.ppm"
    path.unlink(missing_ok=True)
    vm.command("screendump window.ppm")
    raw = path.read_bytes()
    magic, size, depth, pixels = raw.split(b"\n", 3)
    w, h = map(int, size.split())
    if magic != b"P6" or depth != b"255" or w < 1024 or h < 600 or len(pixels) != w*h*3:
        raise RuntimeError(f"{name}: unexpected installed display {size!r}")
    if args.captures and retain:
        (args.captures / (name + ".ppm")).write_bytes(raw)
    # No pointer movement or theme changes. Exclude the panel clock and
    # Bastion's lower-right clock, but include the form, workspace and dock.
    digest = hashlib.sha256(size)
    for y in range(64, h):
        width = w if y < h*2//3 else w*2//3
        digest.update(pixels[y*w*3:(y*w+width)*3])
    return digest.hexdigest()


def launch(vm, query, tag):
    # Overview prefers an existing window to a new launch. Reusing an old
    # window must NOT satisfy the next visit's connection or frame witness.
    start = vm.log.stat().st_size
    vm.keys("alt-spc", ":" + query, "ret")
    for marker in (f"[{tag}] connected", "[LUMEN] first frame attempt="):
        vm.offset = start  # the two producers can run in either order
        vm.expect(marker, 15)
    time.sleep(.6)


def close(vm, tag):
    vm.offset = vm.log.stat().st_size
    vm.keys("esc")
    vm.expect(f"[{tag}] exit", 8)
    vm.expect("[LUMEN] reaped pid=", 8)


def delay_script(n):
    # Pass the background interpreter's PID as $1. Exec preserves the
    # second PID, so we can match BOTH cancellations without guessing PIDs.
    return f"echo v{n} $1 $$ > v{n}.job && exec sleep {DELAY}"


def exercise(vm, args, count, samples=None, *, lock_each=False, compact=False):
    vm.expect(MOUNT)
    vm.expect(GREETER, 90)
    if samples is not None:
        vm.expect("[METRICS] ", 20)
        session_metrics.calibration(vm.log.read_bytes())
    frames = {"greeter": screen(vm, args, "greeter")}
    for n, user in visits(count):
        print(f"visit {n}/{count}: signing in {user}", flush=True)
        vm.keys(":" + user, "tab", ":" + PASSWORDS[user])
        start = vm.log.stat().st_size
        vm.keys("ret")
        desktop["ready"](vm, start)
        time.sleep(.6)
        vm.keys("esc")
        tag = f"v{n}"
        frames[tag] = view = {}

        def frame(phase):
            view[phase] = screen(vm, args, tag + "-" + phase, retain=not compact or n in (1, count))

        frame("desktop")
        if samples is not None:
            session_metrics.observe(vm, user, samples)

        # Ordinary ps has no cross-process view. Use the existing Monitor's
        # task snapshot *before* creating a PTY, and exercise its search UI.
        launch(vm, "sysmon", "SYSMON")
        for query, matches in (("bastion", 1), ("stsh", 0), ("zombie", 0)):
            vm.offset = vm.log.stat().st_size
            vm.keys("ctrl-f", ":" + query, "ret")
            vm.expect(f"[SYSMON] matches={matches}", 6)
            vm.keys("esc")  # clear search
        frame("monitor")
        close(vm, "SYSMON")
        frame("closed")

        launch(vm, "editor", "EDIT")
        vm.keys("ctrl-v")  # nothing from the preceding user's clipboard
        time.sleep(.4)
        vm.keys(":" + tag, "ctrl-a", "ctrl-c", "ctrl-g", "ctrl-u", ":" + tag, "dot", ":txt", "ret")
        vm.expect(f"[EDIT] saved /home/{user}/{tag}.txt (1 lines)", 10)
        frame("editor")
        if lock_each:
            # Keep this exact document alive. A new, empty desktop isn't
            # an unlock, and showing the old document isn't a lock.
            vm.offset = vm.log.stat().st_size
            vm.keys("ctrl-alt-l")
            vm.expect("[BASTION] lock ready", 10)
            frame("locked")
            vm.keys(":" + PASSWORDS[user], "ret")
            vm.expect("[LUMEN] session resumed", 15)
            frame("resumed")
            if view["locked"] == view["editor"] or view["resumed"] != view["editor"]:
                raise RuntimeError(f"{tag}: lock or resume did not preserve the Editor window")
        close(vm, "EDIT")

        launch(vm, "term", "TERM")
        if n == 1:
            desktop["provision"](vm)
        vm.line(f"echo {tag} $$ $(whoami) $(pwd) > {tag}.id")
        vm.line(f"vigictl status > {tag}.svc")
        vm.line(f"echo '{delay_script(n)}' > {tag}.sh")
        start = vm.line(f"stsh -c 'stsh {tag}.sh $$ && echo late > {tag}.late && sync' &")
        started = time.monotonic()
        witness = None
        if samples is not None:
            # Don't type across the background launch. Fence the next scan
            # separately at the foreground Enter, not at the start of typing.
            background = wait_pid(vm, start, session_metrics.sleep_pid, phase="background")
            witness = partial(session_metrics.sleep_pid, background=background)
        # Only the armed job can create this file. This foreground command
        # must run while that job is still outstanding, even on the last visit.
        interrupt(vm, tag, f"grep {tag} {tag}.job && sync && sleep 30", witness=witness)
        frame("terminal")
        # Don't assume which owner will cancel the outstanding job.
        # The independent replay below checks both permitted paths.
        desktop["confirm_sign_out"](vm)
        vm.expect("[VIGIL] bastion scope drained generation=", 12)
        vm.expect(GREETER, 15)
        if n == count:
            # The next visit normally outlasts the delayed write. Don't let
            # monitor quit suppress it on the last visit.
            time.sleep(max(0, started + DELAY + 2 - time.monotonic()))
        frame("greeter")
        if samples is not None:
            session_metrics.observe(vm, "greeter", samples)
        if args.captures:
            with (vm.log.parent / "frames.log").open("a") as out:
                print(json.dumps({"visit": n, "user": user, **view}), file=out)
    return frames


def check_windows(frames, count, lock_each):
    greeter = frames.get("greeter")
    empty = frames.get("v1", {}).get("desktop")
    if not greeter or not empty or len(frames) != count + 1:
        raise RuntimeError("incomplete display observations")
    edited = set()
    terminals = set()
    locks = {}
    for n, user in visits(count):
        view = frames.get(f"v{n}", {})
        if (view.get("greeter") != greeter or view.get("desktop") != empty
                or view.get("closed") != empty):
            raise RuntimeError(f"visit {n}: missing greeter or old window on desktop")
        # The document and the Terminal commands both contain the visit tag.
        visible = [view.get(k) for k in ("greeter", "desktop", "monitor", "editor", "terminal")]
        if lock_each:
            visible.append(view.get("locked"))
            if view.get("resumed") != view.get("editor"):
                raise RuntimeError(f"visit {n}: wrong document after unlock")
            # Bastion labels the locked account. With fixed theme and no
            # clock in the digest, each account has its own stable image.
            if locks.setdefault(user, view.get("locked")) != view.get("locked") or (
                    len(set(locks.values())) != len(locks)):
                raise RuntimeError(f"visit {n}: unexpected or shared lock image")
        if (not all(visible) or len(set(visible)) != len(visible)
                or view["editor"] in edited or view["terminal"] in terminals):
            raise RuntimeError(f"visit {n}: missing or stale application window")
        edited.add(view["editor"])
        terminals.add(view["terminal"])


def services(raw, n):
    """Parse the complete five-column vigictl status, including restart counts."""
    lines = (raw or b"").splitlines()
    if not lines or lines[0].split() != b"Service State PID Restarts Last failure".split():
        raise RuntimeError(f"visit {n}: missing service snapshot")
    running = {}
    names = set()
    for line in lines[1:]:
        row = re.fullmatch(rb"(\S+)\s+(Running|Completed)\s+(\d+)\s+(\d+)\s+-", line)
        if not row or row[1] in names:
            raise RuntimeError(f"visit {n}: bad or repeated service row {line!r}")
        name, state, pid, restarts = row.groups()
        names.add(name)
        if int(restarts) != (n-1 if name == b"bastion" else 0):
            raise RuntimeError(f"visit {n}: unexpected restart {line!r}")
        if state == b"Running" and int(pid) > 1 and int(pid) not in running.values():
            running[name] = int(pid)
        elif state != b"Completed" or int(pid):
            raise RuntimeError(f"visit {n}: invalid service PID {line!r}")
    if not {b"bastion", b"lumen-shell", b"citadel-dock", b"dhcp", b"sshd"} <= running.keys():
        raise RuntimeError(f"visit {n}: incomplete running service set {running}")
    return running, len(names)


def check_files(read, owner, n, user, shell, job, sleeper):
    tag = f"v{n}"
    other = SECONDARY if user == PRIMARY else PRIMARY
    expected = {"txt": tag, "id": f"{tag} {shell} {user} /home/{user}\n",
                "sh": delay_script(n) + "\n", "job": f"{tag} {job} {sleeper}\n"}
    for suffix in (*expected, "svc", "late"):
        if read(f"home/{other}/{tag}.{suffix}") is not None:
            raise RuntimeError(f"{tag}: {suffix} leaked into {other}'s home")
    root = f"home/{user}/{tag}."
    if read(root + "late") is not None:
        raise RuntimeError(f"{tag}: delayed write survived logout")
    for suffix, value in expected.items():
        path = root + suffix
        owner(user, "/" + path)
        if read(path) != value.encode():
            raise RuntimeError(f"{tag}: wrong bytes or PID in {path}")
    owner(user, "/" + root + "svc")
    return services(read(root + "svc"), n)


def records(log):
    """Extract lifecycle records from the entire stopped boot, including its tail."""
    text = log.decode(errors="replace").replace("\r", "")
    for error in ("PANIC", "VIGIL-ERROR", "LUMEN-ERROR", "login scope", "COW-BROKE",
                  "autologin OK", "item=installer", "[LUMEN-SRV] bind(", "listener failed",
                  "[DOCK] FAIL", "[DOCK] lumen_connect=", "[INSTALLER] error="):
        if error in text:
            raise RuntimeError(f"unexpected installed diagnostic: {error}")
    if text.count(MOUNT) != 1 or not 0 <= text.find(MOUNT) < text.find(GREETER):
        raise RuntimeError("expected one installed boot before the first greeter")
    last = None
    for tag, body in re.findall(r"\[([A-Z-]+)\] ([^\n]*)", text):
        if tag == "LUMEN" and re.fullmatch(r"window \d+ admin=[01]", body):
            continue  # Terminal's admin indicator during useradd
        if (tag == "TERM" and body == "compositor connection lost"
                and last == "LUMEN confirm sign-out"):
            # A reviewed disconnect may surface as EOF before the close
            # request is read. It never substitutes for the shell's wait.
            last = None
            continue
        if (tag in ("BASTION", "LUMEN", "SHELL", "SYSMON", "EDIT", "TERM", "SIGNAL")
                or (tag == "DOCK" and body.startswith("ready"))
                or (tag == "LUMEN-SRV" and body.startswith("listening"))
                or (tag == "VIGIL" and "scope drained" in body)):
            last = tag + " " + body
            yield last


def check(log, frames, read, owner, count, lock_each=False):
    """Replay guest events independently of the driver's offsets and success waits."""
    check_windows(frames, count, lock_each)
    events = deque(records(log))
    previous = 1
    baseline = None
    n = 0

    def expect(*patterns):
        # Only members of a single group may race (e.g. dock vs shell).
        lines = [events.popleft() if events else "<end>" for _ in patterns]
        fields = []
        for pattern in patterns:
            for line in lines:
                match = re.fullmatch(pattern, line)
                if match:
                    lines.remove(line)
                    fields.extend(map(int, match.groups()))
                    break
            else:
                raise RuntimeError(f"visit {n}: expected {pattern}, got {lines}")
        return fields

    expect("BASTION greeter ready")
    for n, user in visits(count):
        tag = f"v{n}"
        expect(r"LUMEN-SRV listening on /run/lumen\.sock fd=\d+")
        expect("LUMEN ready")
        expect("SHELL ready", "DOCK ready")
        # Attempt and window counters belong to this compositor, not the
        # boot. Every accepted launch needs its own frame and exact wait.
        monitor, = expect(r"LUMEN spawned=sysmon pid=(\d+) attempt=1")
        gid1, tasks, total = expect(r"LUMEN first frame attempt=1 gid=(\d+)",
                                   r"SYSMON connected \d+x\d+ tasks=(\d+) services=(\d+) issues=0")
        for hits in (1, 0, 0):
            expect(f"SYSMON matches={hits}")
        expect("SYSMON exit")
        expect(f"LUMEN reaped pid={monitor} attempt=1")
        editor, = expect(r"LUMEN spawned=editor pid=(\d+) attempt=2")
        gid2, = expect(r"LUMEN first frame attempt=2 gid=(\d+)",
                       rf"EDIT connected \d+x\d+ file=/home/{user}/untitled\.txt")
        expect(rf"EDIT saved /home/{user}/{tag}\.txt \(1 lines\)")
        if lock_each:
            # Each sender logs after its pipe write. The receiver can log
            # first, but both lock records must precede either unlock record.
            expect("LUMEN lock requested", "BASTION lock ready")
            expect("BASTION unlocked", "LUMEN session resumed")
        expect("EDIT exit")
        expect(f"LUMEN reaped pid={editor} attempt=2")
        terminal, = expect(r"LUMEN spawned=terminal pid=(\d+) attempt=3")
        gid3, = expect(r"LUMEN first frame attempt=3 gid=(\d+)", f"TERM cwd=/home/{user}",
                       r"TERM connected \d+x\d+ cols=\d+ rows=\d+")
        if not 0 < gid1 < gid2 < gid3:
            raise RuntimeError(f"{tag}: reused or invalid window ID")
        witness = r"SIGNAL pid=(\d+) /bin/sleep killed by signal 2"
        provision = expect(witness) if n == 1 else []
        foreground, = expect(witness)
        expect("LUMEN confirm sign-out")
        cancellation = (r"SIGNAL pid=(\d+) /bin/stsh killed by signal (?:15|9)",
                        r"SIGNAL pid=(\d+) /bin/sleep killed by signal (?:15|9)")
        # A future Terminal may cancel and wait for both jobs before
        # closing. Require their exact PIDs even if the direct wait is clean.
        direct = bool(events) and events[0].startswith("SIGNAL ")
        if direct:
            job, sleeper = expect(*cancellation)
        shell, = expect(r"TERM shell reaped pid=(\d+)")
        if not direct:
            expect("TERM shell or job wait unresolved")
        expect("TERM exit")
        expect(f"LUMEN reaped pid={terminal} attempt=3")
        expect("LUMEN direct children drained")
        if direct:
            expect("LUMEN signed out")
            expect("BASTION session ended")
        else:
            expect("LUMEN terminal job wait unresolved")
            expect("BASTION reviewed logout needs scope drain")
            job, sleeper = expect(*cancellation)
        # Stock Vigil reports the final zero-member barrier (including
        # zombies), not the individual orphan waits of a trace build.
        expect(f"VIGIL bastion scope drained generation={n}")
        expect("BASTION greeter ready")

        running, rows = check_files(read, owner, n, user, shell, job, sleeper)
        # At the idle Monitor sample the only additional processes are PID 1,
        # Lumen and Monitor itself. No PTY, old app or background worker.
        if total != rows or tasks != len(running) + 3:
            raise RuntimeError(f"{tag}: unexpected snapshot: {tasks} tasks, {total} services, {running}")
        bastion = running.pop(b"bastion")
        if baseline is None:
            baseline = running
        if running != baseline or max(running.values()) >= monitor:
            raise RuntimeError(f"{tag}: changed panel or boot service: {running}")
        # Aegis allocates PIDs monotonically within this one boot.
        pids = [previous, bastion, monitor, editor, terminal, shell, *provision, job, sleeper, foreground]
        if pids != sorted(set(pids)):
            raise RuntimeError(f"{tag}: stale or misattributed PIDs {pids}")
        previous = foreground
    if events:
        raise RuntimeError(f"unexpected activity after last logout: {events[0]}")


def run(work, args, count, metrics=False, *, lock_each=False, compact=False, probes=None):
    samples = None
    if metrics:
        session_metrics.instrument(work, probes)
        samples = []
    with installer["boot"](work, args, False) as vm:
        try:
            frames = exercise(vm, args, count, samples, lock_each=lock_each, compact=compact)
        except Exception:
            with suppress(OSError, RuntimeError):
                installer["capture"](vm, args, "failure")
            raise
    check_boot(vm.log)
    image = installer["check_disk"](work, work / "disk.raw", 512, False, True)
    for user in (PRIMARY, SECONDARY):
        check_owner(image, user, "/home/" + user, "directory")
    check(vm.log.read_bytes(), frames, partial(file_bytes, image), partial(check_owner, image), count, lock_each)
    if metrics:
        session_metrics.check(samples, count)
        print(f"PASS: {count} measured desktop/greeter pairs, including {session_metrics.WARMUP} warm-up")


def host_check(count):
    """Exercise the same checker with complete and individually corrupted visits."""
    from unittest import TestCase
    test = TestCase()
    frames = {"greeter": "login"}
    files = {}
    log = f"{MOUNT}, 123 blocks\n{GREETER}\n"
    for n, user in visits(count):
        p = 20*n
        frames[f"v{n}"] = dict(greeter="login", desktop="empty", monitor="monitor",
                               closed="empty", editor=f"edited{n}", terminal=f"term{n}")
        root = f"home/{user}/v{n}."
        files[root+"txt"] = f"v{n}".encode()
        files[root+"id"] = f"v{n} {p+4} {user} /home/{user}\n".encode()
        files[root+"sh"] = f"echo v{n} $1 $$ > v{n}.job && exec sleep 15\n".encode()
        files[root+"job"] = f"v{n} {p+6} {p+7}\n".encode()
        files[root+"svc"] = f"""Service State PID Restarts Last failure
dhcp Running 2 0 -
sshd Running 3 0 -
lumen-shell Running 4 0 -
citadel-dock Running 5 0 -
bastion Running {p} {n-1} -
""".encode()
        log += f"""[LUMEN-SRV] listening on /run/lumen.sock fd=4
[LUMEN] ready
[DOCK] ready
[SHELL] ready
[LUMEN] spawned=sysmon pid={p+1} attempt=1
[SYSMON] connected 820x600 tasks=8 services=5 issues=0
[LUMEN] first frame attempt=1 gid=3
[SYSMON] matches=1
[SYSMON] matches=0
[SYSMON] matches=0
[SYSMON] exit
[LUMEN] reaped pid={p+1} attempt=1
[LUMEN] spawned=editor pid={p+2} attempt=2
[LUMEN] first frame attempt=2 gid=4
[EDIT] connected 820x600 file=/home/{user}/untitled.txt
[EDIT] saved /home/{user}/v{n}.txt (1 lines)
[EDIT] exit
[LUMEN] reaped pid={p+2} attempt=2
[LUMEN] spawned=terminal pid={p+3} attempt=3
[TERM] cwd=/home/{user}
[TERM] connected 820x600 cols=80 rows=30
[LUMEN] first frame attempt=3 gid=5
"""
        if n == 1:
            log += "[SIGNAL] pid=25 /bin/sleep killed by signal 2\n"
        log += f"""[cpu0 t14.05] [PROC] exec pid={p+8} ppid={p+4} /bin/sleep
[cpu0 t15.01] [SIGNAL] pid={p+8} /bin/sleep killed by signal 2
[LUMEN] confirm sign-out
[DOCK] connection lost
[TERM] shell reaped pid={p+4}
[TERM] shell or job wait unresolved
[TERM] exit
[LUMEN] reaped pid={p+3} attempt=3
[LUMEN] direct children drained
[LUMEN] terminal job wait unresolved
[BASTION] reviewed logout needs scope drain
[SIGNAL] pid={p+7} /bin/sleep killed by signal 15
[SIGNAL] pid={p+6} /bin/stsh killed by signal 15
[VIGIL] bastion scope drained generation={n}
{GREETER}
"""

    def verify(text=log, data=files, views=frames, sessions=count, lock_each=False):
        owners = []
        check(text.replace("\n", "\r\n").encode(), views, data.get,
              lambda user, path: owners.append((user, path)), sessions, lock_each)
        test.assertCountEqual(owners, [(path.split("/")[1], "/" + path) for path in files])

    verify()
    requested, ready = "[LUMEN] lock requested\n", "[BASTION] lock ready\n"
    unlocked, resumed = "[BASTION] unlocked\n", "[LUMEN] session resumed\n"
    lock = requested + ready + unlocked + resumed
    locked_log = log.replace("[EDIT] exit", lock + "[EDIT] exit")
    locked_views = frames | {f"v{n}": frames[f"v{n}"] | {"locked": f"lock-{user}", "resumed": f"edited{n}"}
                             for n, user in visits(count)}
    verify(locked_log, views=locked_views, lock_each=True)
    for valid in (requested + ready + resumed + unlocked, ready + requested + unlocked + resumed,
                  ready + requested + resumed + unlocked):
        verify(locked_log.replace(lock, valid, 1), views=locked_views, lock_each=True)
    for bad in (locked_log.replace(lock, "", 1), locked_log.replace(lock, lock + lock, 1),
                locked_log.replace(unlocked, "", 1), locked_log.replace(resumed, "", 1),
                locked_log.replace(unlocked, resumed, 1), locked_log.replace(resumed, unlocked, 1),
                locked_log.replace(lock, requested + resumed + ready + unlocked, 1),
                locked_log.replace("unlocked", "sign-in declined", 1)):
        with test.assertRaises(RuntimeError):
            verify(bad, views=locked_views, lock_each=True)
    for bad in ({"locked": "edited1"}, {"locked": f"lock-{SECONDARY}"}, {"resumed": "edited2"}):
        with test.assertRaises(RuntimeError):
            verify(locked_log, views=locked_views | {"v1": locked_views["v1"] | bad}, lock_each=True)
    verify(log.replace("[TERM] shell reaped", "[TERM] compositor connection lost\n[TERM] shell reaped"))
    cancelled = ("[SIGNAL] pid=27 /bin/sleep killed by signal 15\n"
                 "[SIGNAL] pid=26 /bin/stsh killed by signal 15\n")
    direct = log.replace(cancelled, "", 1).replace("[TERM] shell reaped pid=24\n",
                                                  cancelled + "[TERM] shell reaped pid=24\n", 1)
    direct = direct.replace("[TERM] shell or job wait unresolved\n", "", 1)
    direct = direct.replace("[LUMEN] terminal job wait unresolved\n[BASTION] reviewed logout needs scope drain",
                            "[LUMEN] signed out\n[BASTION] session ended", 1)
    verify(direct)
    with test.assertRaises(RuntimeError):
        verify(direct.replace(cancelled, ""))
    with test.assertRaises(RuntimeError):
        verify(sessions=count+1)
    with test.assertRaises(RuntimeError):
        verify(log.removesuffix(GREETER + "\n"))
    for old, bad in (("[DOCK] ready", "[DOCK] ready\n[DOCK] ready"),
                     ("[SHELL] ready", ""), ("[LUMEN] ready", "[LUMEN] ready\n[LUMEN] ready"),
                     ("tasks=8", "tasks=9"), ("matches=0", "matches=1"), ("matches=1", ""),
                     ("gid=4", "gid=3"), ("first frame attempt=2", "first frame attempt=1"),
                     ("reaped pid=42", "reaped pid=43"), ("reaped pid=63 attempt=3", "reaped pid=63 attempt=1"),
                     ("[LUMEN] reaped pid=61 attempt=1", ""), ("shell reaped pid=64", "shell reaped pid=65"),
                     ("[TERM] shell reaped pid=64", ""), ("[LUMEN] direct children drained", ""),
                     ("pid=67 /bin/sleep", "pid=69 /bin/sleep"), ("pid=68 /bin/sleep", "pid=68 /bin/cat"),
                     ("generation=3", "generation=2"), ("[VIGIL] bastion scope drained generation=3", ""),
                     ("[BASTION] reviewed logout needs scope drain", "[BASTION] session ended")):
        with test.subTest(old=old), test.assertRaises(RuntimeError):
            verify(log.replace(old, bad, 1))
    for extra in ("PANIC", "[VIGIL-ERROR] bastion:", GREETER, "[LUMEN] reaped pid=83 attempt=3"):
        with test.assertRaises(RuntimeError):
            verify(log + extra)
    for key, bad in (("desktop", "term1"), ("closed", "old"), ("greeter", "empty"),
                     ("editor", "edited1"), ("terminal", "term1"), ("monitor", "empty")):
        with test.assertRaises(RuntimeError):
            verify(views=frames | {"v3": frames["v3"] | {key: bad}})
    status = files["home/river/v3.svc"]
    for path, bad in (("river/v3.txt", b"v1"), ("reed/v2.id", b"v2 44 river /home/river\n"),
                      ("river/v3.job", files["home/river/v1.job"]), ("reed/v2.job", None),
                      ("river/v3.late", b""), ("reed/v3.late", b"late\n"), ("reed/v3.txt", b"v3"),
                      ("river/v3.svc", files["home/river/v1.svc"]),
                      ("river/v3.svc", status.replace(b"4 0 -", b"7 0 -")),
                      ("river/v3.svc", status.replace(b"5 0 -", b"5 1 -"))):
        with test.subTest(path=path), test.assertRaises(RuntimeError):
            verify(data=files | {"home/" + path: bad})
    print("host check: rejected stale windows, work, waits, services and disk evidence (no VM)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", nargs="?", type=Path, help="matching development desktop ISO")
    parser.add_argument("--code", type=Path, default="/usr/share/OVMF/OVMF_CODE_4M.fd")
    parser.add_argument("--vars", type=Path, default="/usr/share/OVMF/OVMF_VARS_4M.fd")
    parser.add_argument("--captures", type=Path, help="retain serial logs and visit screenshots")
    parser.add_argument("--sessions", type=int, default=3, help="alternating logins (minimum/default 3)")
    parser.add_argument("--lock-each", action="store_true", help="lock and verify the open document every visit")
    parser.add_argument("--compact", action="store_true", help="retain hashes for all frames, pixels only on first/last visit")
    parser.add_argument("--metrics", action="store_true", help="instrument only a disposable install; minimum 6 visits")
    parser.add_argument("--metrics-probes", type=Path, metavar="DIR",
                        help="use matching prebuilt normal and measured Vigil files with --metrics")
    parser.add_argument("--host-check", action="store_true", help="test evidence rules without QEMU")
    args = parser.parse_args()
    if args.sessions < 3:
        parser.error("--sessions must cover at least three visits")
    if args.metrics and args.sessions < session_metrics.MIN_VISITS:
        parser.error("--metrics requires at least six visits")
    if args.metrics_probes is not None:
        if not args.metrics or args.host_check:
            parser.error("--metrics-probes requires a --metrics guest run")
        for name in ("normal", "measured"):
            path = args.metrics_probes / name
            if not path.is_file() or not path.stat().st_size:
                parser.error(f"expected a nonempty Vigil binary: {path}")
    if args.host_check:
        if args.iso:
            parser.error("--host-check does not boot an ISO")
        host_check(args.sessions)
        if args.metrics:
            session_metrics.host_check()
        return
    if not args.iso or not args.iso.is_file():
        parser.error("provide a development desktop ISO or use --host-check")
    print("development desktop SHA-256:", installer["digest"](args.iso).hex(), flush=True)
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    with installed_primary(args.iso, args.code, args.vars, desktop=True,
                           captures=args.captures) as (work, setup):
        run(work, setup, args.sessions, args.metrics, lock_each=args.lock_each, compact=args.compact,
            probes=args.metrics_probes)
    print(f"PASS: {args.sessions} alternating installed sessions, {3*args.sessions} app waits, "
          f"{args.sessions} armed jobs cancelled and signed out through the final greeter, "
          f"{args.sessions-1} switches, {args.sessions if args.lock_each else 0} verified lock cycles")


if __name__ == "__main__":
    main()
