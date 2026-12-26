"""Optional G2 instrumentation for test-session-endurance's disposable disk."""
import hashlib
import os
from pathlib import Path
import re
import subprocess
import time

from catalog_guest import file_bytes
from session_accounts import PRIMARY, SECONDARY, inject


TOOLS = Path(__file__).resolve().parent
PERSISTENT = {"init", "chronos", "sshd", "dhcp", "lumen-shell", "citadel-dock"}
PHASES = ("base", "reserved", "touched", "unmapped", "shared", "alias", "released")
WARMUP = 2
MIN_VISITS = 6
MAPPING = 4096  # KiB
NOISE = 512
VM_LIMIT = 128
FREE_LIMIT = 2048
SCAN = re.compile(rb"\[METRICS\] [^\r\n]*\r?\n")


def build(directory):
    """Build both variants with the same toolchain, optionally on a separate host."""
    cc = os.environ.get("STATIC_CC", "musl-gcc")
    strip = os.environ.get("STRIP", "strip")
    for name in ("normal", "measured"):
        probe = [TOOLS / "session-metrics-probe.c", "-Wl,--wrap=nanosleep"] if name == "measured" else []
        subprocess.run([cc, "-static", "-O2", "-Wall", "-Wextra", "-o", directory / name,
                        TOOLS.parent / "user/bin/vigil/main.c", *probe], check=True)
        subprocess.run([strip, directory / name], check=True)


def instrument(work, probes=None):
    """Only called inside installed_primary, after its GPT and filesystem checks."""
    if probes is None:
        probes = work
        build(probes)
    normal = (probes / "normal").read_bytes()
    if not normal or file_bytes(work / "root.ext2", "bin/vigil") != normal:
        raise RuntimeError("Vigil build does not match the installed ISO; refusing instrumentation")
    measured = (probes / "measured").read_bytes()
    if not measured or measured == normal:
        raise RuntimeError("expected a distinct measured Vigil build")
    inject(work, {"bin/vigil": measured}, executables=("bin/vigil",))
    print("disposable Vigil SHA-256:", hashlib.sha256(measured).hexdigest(), flush=True)


def calibration(log):
    rows = re.findall(rb"\[ACCOUNTING\] ([a-z]+) (\d+) (\d+)\r?\n", log)
    if (log.count(b"[ACCOUNTING]") != len(PHASES)
            or [r[0].decode() for r in rows] != list(PHASES)):
        raise RuntimeError("incomplete or repeated accounting calibration")
    base_vm, base_free = map(int, rows[0][1:])
    for (name, vm, free), mapped, backed in zip(rows, (0, 1, 1, 0, 1, 2, 0), (0, 0, 1, 0, 1, 1, 0)):
        if (min(int(vm), int(free)) <= 0 or abs(int(vm) - base_vm - mapped*MAPPING) > VM_LIMIT
                or abs(base_free - int(free) - backed*MAPPING) > NOISE):
            raise RuntimeError(f"unexpected mapped/free KiB at {name.decode()}: {rows}")


def parse(line, desktop):
    match = re.fullmatch(rb"\[METRICS\] free=(\d+) us=(\d+) (.+)", line)
    if not match or int(match[1]) <= 0:
        raise RuntimeError(f"missing resource counters: {line!r}")
    tasks = {}
    pids = set()
    for token in match[3].split():
        row = re.fullmatch(rb"([a-z-]+):([1-9]\d*):(\d+):([1-9]\d*)", token)
        if not row or row[1].decode() in tasks or int(row[2]) in pids:
            raise RuntimeError(f"missing or duplicate task counters: {token!r}")
        tasks[row[1].decode()] = tuple(map(int, row.groups()[1:]))
        pids.add(int(row[2]))
    expected = PERSISTENT | {"bastion"} | ({"lumen"} if desktop else set())
    if tasks.keys() != expected or tasks["init"][0] != 1:
        raise RuntimeError(f"unexpected idle task set: {tasks}")
    return tasks, int(match[1]), int(match[2])


def check(samples, count):
    """Compare each phase with its own first post-warmup observation."""
    histories = {}
    persistent = None
    last = 1
    if count < MIN_VISITS or len(samples) != 2*count:
        raise RuntimeError("incomplete login/greeter pairs")
    for i, (phase, line) in enumerate(samples):
        visit = i // 2 + 1
        desktop = i % 2 == 0
        user = PRIMARY if visit % 2 else SECONDARY
        if phase != (user if desktop else "greeter"):
            raise RuntimeError(f"visit {visit}: wrong sampling phase: {phase}")
        tasks, free, _ = parse(line, desktop)
        current = {name: tasks[name][0] for name in PERSISTENT}
        if persistent is not None and persistent != current:
            raise RuntimeError("persistent service changed PID")
        persistent = current
        bastion = tasks["bastion"][0]
        if desktop:
            if (visit > 1 and bastion != last) or tasks["lumen"][0] <= bastion:
                raise RuntimeError("unexpected desktop generation")
            last = tasks["lumen"][0]
        elif bastion <= last:
            raise RuntimeError("stale greeter")
        else:
            last = bastion
        slots = {name: row[1] for name, row in tasks.items()}
        memory = {name: row[2] for name, row in tasks.items()} | {"used": -free}
        if visit <= WARMUP:
            continue
        history = histories.setdefault(phase, [])
        if history:
            old_slots, old_memory = history[0]
            if slots != old_slots:
                raise RuntimeError(f"{visit} {phase}: descriptor drift: {old_slots} -> {slots}")
            for name, now in memory.items():
                limit = FREE_LIMIT if name == "used" else VM_LIMIT
                if now - old_memory[name] > limit:
                    raise RuntimeError(f"{visit} {phase}: {name} grew by {now - old_memory[name]} KiB")
                if len(history) >= 2:
                    a, b = [entry[1][name] for entry in history[-2:]]
                    if a < b < now and now - a > 64:
                        raise RuntimeError(f"{visit} {phase}: unexplained {name} growth {now - a} KiB")
        history.append((slots, memory))


def sleep_pid(log, *, background=None):
    """Observe one armed sleep, then that same PID alongside a newer sleep."""
    for row in SCAN.findall(log):
        # Unlike an idle sample, a scan during exec can contain transient
        # tasks. Only complete sleep records can establish readiness.
        pids = re.findall(rb" sleep:([1-9]\d*):\d+:[1-9]\d*(?=\s)", row)
        if not pids or len(pids) != row.count(b" sleep:"):
            continue
        if background is None and len(pids) == 1:
            return pids[0]
        if pids == [background]:
            continue
        # PIDs increase within this boot; /proc enumeration need not.
        if background is not None and len(pids) == 2 and background in pids:
            newest = max(pids, key=int)
            if int(newest) > int(background):
                return newest
        raise RuntimeError(f"unexpected sleep PIDs {pids}, background={background}; Ctrl+C not sent")
    return None


def observe(vm, phase, samples):
    """Take the first complete scan started after the idle screen settled."""
    offset = vm.log.stat().st_size
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        log = vm.log.read_bytes()[offset:]
        # The first line could have been in progress at the screenshot.
        rows = SCAN.findall(log)
        if len(rows) >= 2:
            line = rows[1].rstrip()
            tasks, free, us = parse(line, phase != "greeter")
            print(f"{phase}: {len(tasks)} processes, {sum(t[1] for t in tasks.values())} fds, "
                  f"{sum(t[2] for t in tasks.values())} mapped KiB, {free} free KiB, "
                  f"RSS unknown, {us} us", flush=True)
            samples.append((phase, line))
            return
        time.sleep(.1)
    raise RuntimeError(f"{phase}: missing fresh idle measurements")


def host_check():
    from tempfile import TemporaryDirectory
    from unittest import TestCase
    from unittest.mock import patch

    test = TestCase()
    with TemporaryDirectory() as temp:
        work = Path(temp)
        probes = work / "probes"
        probes.mkdir()
        with patch(__name__ + ".file_bytes", return_value=b"normal"), \
                patch(__name__ + ".inject") as replace, patch(__name__ + ".build") as compile_pair:
            for normal, measured in ((b"other", b"sample"), (b"normal", b""), (b"normal", b"normal")):
                (probes / "normal").write_bytes(normal)
                (probes / "measured").write_bytes(measured)
                with test.assertRaises(RuntimeError):
                    instrument(work, probes)
            replace.assert_not_called()
            (probes / "measured").write_bytes(b"sample")
            with patch("builtins.print"):
                instrument(work, probes)
            compile_pair.assert_not_called()
            replace.assert_called_once_with(work, {"bin/vigil": b"sample"}, executables=("bin/vigil",))
            replace.reset_mock()
            (work / "normal").write_bytes(b"normal")
            (work / "measured").write_bytes(b"sample")
            with patch("builtins.print"):
                instrument(work)
            compile_pair.assert_called_once_with(work)
            replace.assert_called_once_with(work, {"bin/vigil": b"sample"}, executables=("bin/vigil",))

    # One armed sleeper alone is not a foreground witness. The newer PID
    # can appear first in /proc, and it must be numerically greater.
    row = b"[METRICS] free=10000 us=200 stsh:12:4:2460"
    background = b" sleep:29:3:1772"
    foreground = b" sleep:104:3:1772"
    one = row + background + b"\r\n"
    both = row + foreground + background + b"\r\n"
    pid = sleep_pid(one)
    test.assertEqual(pid, b"29")
    test.assertIsNone(sleep_pid(one + both[:-2], background=pid))
    test.assertEqual(sleep_pid(one + both, background=pid), b"104")
    test.assertEqual(sleep_pid(row + background + foreground + b"\n", background=pid), b"104")
    with test.assertRaises(RuntimeError):
        sleep_pid(both)
    for bad in (row + foreground + b"\n", both.replace(b"104", b"29"),
                both.replace(b"104", b"18"), row + foreground + background + b" sleep:105:3:1772\n"):
        with test.assertRaises(RuntimeError):
            sleep_pid(bad, background=pid)

    data = b"".join(f"[ACCOUNTING] {phase} {vm} {free}\n".encode()
                    for phase, vm, free in zip(PHASES, (100, 4196, 4196, 100, 4196, 8292, 100),
                                                (9000, 9000, 4904, 9000, 4904, 4904, 9000)))
    calibration(data)
    for bad in (data + data, data.replace(b"alias", b"unknown"), data.replace(b"8292", b"100")):
        with test.assertRaises(RuntimeError):
            calibration(bad)
    samples = []
    for i in range(MIN_VISITS):
        row = b"[METRICS] free=10000 us=200 " + b" ".join(
            f"{name}:{pid}:3:1024".encode() for pid, name in enumerate(sorted(PERSISTENT, key=lambda n: (n != "init", n)), 1))
        samples.append((SECONDARY if i % 2 else PRIMARY,
                        row + f" bastion:{20+i*2}:5:100 lumen:{21+i*2}:11:200".encode()))
        samples.append(("greeter", row + f" bastion:{22+i*2}:5:100".encode()))
    check(samples, MIN_VISITS)
    with test.assertRaises(RuntimeError):
        check(samples, MIN_VISITS + 1)
    with test.assertRaises(RuntimeError):
        check([(SECONDARY, samples[0][1]), *samples[1:]], MIN_VISITS)
    for old, bad in ((b"init:1", b"init:3"), (b"free=10000", b"free=5000"), (b"us=200", b""),
                     (b":3:1024", b":4:1024"), (b":3:1024", b":3:1224"), (b"sshd", b"unknown"),
                     (b"bastion:32", b"bastion:30"), (b":3:1024", b":-1:1024")):
        with test.assertRaises(RuntimeError):
            check(samples[:-1] + [("greeter", samples[-1][1].replace(old, bad))], MIN_VISITS)
    samples[-3] = ("greeter", samples[-3][1].replace(b"10000", b"9950"))
    samples[-1] = ("greeter", samples[-1][1].replace(b"10000", b"9900"))
    with test.assertRaises(RuntimeError):
        check(samples, MIN_VISITS)
    print("host check: accounting, missing counters, stale tasks and growth limits (no VM)")
