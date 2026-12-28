#!/usr/bin/env python3
"""Drive a duration-matched graphical soak (600 s control by default)."""
import argparse
import hashlib
from pathlib import Path
import re
import runpy
import time

from qemu_guest import machine

CONTROL = 600
READY = (b"[BASTION] greeter ready", b"[LUMEN] ready", b"[DOCK] ready", b"[SHELL] ready",
         b"[STRESS] lumen UP after wait")
WORKERS = (b"app-churn", b"memfd-fork", b"fs-churn", b"fork-storm", b"pipe-churn")
APPS = (b"CALC", b"TERM", b"EDIT", b"SYSMON")
CLIENT = re.compile(rb"\[(CALC|TERM|EDIT|SYSMON)\] (connected|exit)\b")
HEARTBEAT = re.compile(rb"\[STRESS\] t=(\d+)s alive([^\r\n]*)")
REAP = re.compile(rb"\[STRESS\] reaped ([\w-]+) pid=(\d+) completed=(\d+) errors=(\d+)")
CYCLE = re.compile(rb"\[STRESS\] app reaped cycle=(\d+) pid=(\d+)")
FATAL = (b"PANIC", b"COW-BROKE", b"[VIGIL-ERROR]", b"freelist full",
         b"[STRESS] FAIL", b"[TERM] pty failed", b"compositor connection lost",
         b"[EDIT] file error")


def markers(seconds):
    # Allow enough time to witness a minute clock change, even for a pilot.
    if not 120 <= seconds <= 86400 or seconds % 10:
        raise ValueError("duration must be a multiple of 10 in 120..86400 seconds")
    return (b"[STRESS] start: %ds, %d workers" % (seconds, len(WORKERS)),
            b"[STRESS] DONE all-alive after %ds, 0 total worker errors" % seconds)


def check(data, clocks, painted, seconds=CONTROL, min_cycles=0):
    """Return every failure, even if the guest printed a success banner."""
    start, done = markers(seconds)
    issues = [f"missing {marker.decode()}" for marker in (*READY, start, done) if marker not in data]
    if data.count(b"[STRESS] start:") != 1 or data.count(b"[STRESS] DONE") != 1:
        issues.append("expected one workload and one completion")
    beats = list(HEARTBEAT.finditer(data))
    times = [int(m[1]) for m in beats]
    if (len(times) != seconds // 10 or times[-1] < seconds or
            beats[0].start() < data.find(start) or
            any(not 0 < b - a <= 30 for a, b in zip([0] + times, times))):
        issues.append("missing or interrupted heartbeats")
    cycles = list(CYCLE.finditer(data))
    if len(cycles) < min_cycles:
        issues.append(f"only {len(cycles)} of {min_cycles} required app cycles")
    if any(data.count(marker) != 1 for marker in READY):
        issues.append("unexpected session or panel replacement")
    if len({m[2] for m in cycles}) != len(cycles):
        issues.append("reused app PID")
    reaped = 0
    previous = [0] * len(WORKERS)
    for beat in beats:
        while reaped < len(cycles) and cycles[reaped].end() <= beat.start():
            reaped += 1
        fields = beat[2].split()
        if len(fields) != len(WORKERS):
            issues.append("incomplete worker report")
            break
        for i, name in enumerate(WORKERS):
            pair = re.fullmatch(name + rb"=(\d+)/0", fields[i])
            if not pair or int(pair[1]) <= previous[i]:
                issues.append(f"{name.decode()} errored or stalled at {beat[1].decode()}s")
            else:
                previous[i] = int(pair[1])
        # The guest logs a successful wait before the compositor cooldown,
        # then increments the completed count. At most one can be in flight.
        if not 0 <= reaped - previous[0] <= 1:
            issues.append(f"app count disagrees with reaps at {beat[1].decode()}s")
    reaps = list(REAP.finditer(data))
    if ([m[1] for m in reaps] != list(WORKERS) or
            len({int(m[2]) for m in reaps if int(m[2]) > 0}) != len(WORKERS) or
            any(int(m[4]) or int(m[3]) < previous[i] for i, m in enumerate(reaps)) or
            not beats or reaps[0].start() < beats[-1].end() or
            reaps[-1].end() > data.find(done)):
        issues.append("missing, failed or out-of-order worker cleanup")
    # The clock normally changes once per minute. At a 28-second sample
    # interval three equal frames are possible, but not five in a row.
    if (len(clocks) < max(4, seconds * 18 // CONTROL) or len(set(clocks)) < 2
            or any(len(set(clocks[i-4:i+1])) == 1 for i in range(4, len(clocks)))):
        issues.append("top bar clock did not keep advancing")
    # Entry, visible frame, cooperative close, exit and successful wait must
    # all agree. A socket probe or the first launch alone is not churn.
    clients = list(CLIENT.finditer(data))
    expected = [APPS[i % len(APPS)] for i in range(len(cycles))]
    if (len(cycles) < len(APPS) or painted != expected or
            not reaps or int(reaps[0][3]) != len(cycles) or
            len(clients) != 2 * len(cycles) or
            any(int(m[1]) != i+1 or int(m[2]) <= 0 or
                clients[2*i].groups() != (expected[i], b"connected") or
                clients[2*i+1].groups() != (expected[i], b"exit") or
                not clients[2*i+1].end() < m.start() <
                (clients[2*i+2].start() if i+1 < len(cycles) else reaps[0].start())
                for i, m in enumerate(cycles))):
        issues.append("incomplete application cycles")
    mid = next((m.start() for m in beats if int(m[1]) >= seconds // 2), len(data))
    if not all(CYCLE.search(part) for part in (data[:mid], data[mid:])):
        issues.append("no evidence of sustained application churn")
    for marker in FATAL:
        hits = data.count(marker)
        if hits:
            issues.append(f"{marker.decode()}: {hits} occurrences")
    return issues


def clock_sample(pixels):
    clock = b"".join(pixels[(y*1280+560)*3:(y*1280+720)*3] for y in range(4, 30))
    return hashlib.sha256(clock).hexdigest()


def terminal_frame(data):
    """Right edge and top of a centered Terminal on the 1280x800 desktop."""
    geometry = re.match(rb" (\d+)x(\d+) cols=\d+ rows=\d+\b", data)
    if not geometry:
        raise RuntimeError("Missing Terminal client geometry")
    width, height = map(int, geometry.groups())
    if not (400 <= width <= 1278 and height >= 300):
        raise RuntimeError(f"Unexpected Terminal geometry: {geometry.group()!r}")
    # The frame adds a one-pixel border and a title bar. Tall clients
    # start immediately below the panel, even if they exceed the work area.
    return (1280+width+2)//2, 34 + max(0, (800-34-96-height-32)//2)


def observe_client(ui, tag):
    """The VM owns the window. Use normal close actions, not signal rights."""
    def sample(pixels):
        return b"".join(pixels[(y*1280+480)*3:(y*1280+800)*3:12]
                        for y in range(300, 500, 4))

    ui.vm.expect(f"[{tag.decode()}] connected", 8)
    time.sleep(.75)
    if tag == b"TERM":
        ui.move(1190, 180)  # uncover the close button on subsequent launches
    pixels = ui.screen()
    visible = sample(pixels)
    if tag == b"TERM":
        # Esc goes to the PTY. Verify the actual title-bar control before
        # clicking it, since the active font determines the client size.
        right, top = terminal_frame(ui.vm.log.read_bytes()[ui.vm.offset:])
        ui.check_close(pixels, right, top)
        ui.click(right-17, top+15)
    else:
        ui.vm.keys("esc")
    ui.vm.expect(f"[{tag.decode()}] exit", 8)
    time.sleep(.2)
    if sum(a != b for a, b in zip(visible, sample(ui.screen()))) < 1000:
        raise RuntimeError(f"{tag.decode()} did not visibly open and close")


def run(iso, work, seconds=CONTROL, min_cycles=0):
    banner, _ = markers(seconds)
    work.mkdir(parents=True, exist_ok=False)
    command = ["qemu-system-x86_64", "-machine", "pc", "-cpu", "max", "-accel", "tcg",
               "-cdrom", str(iso.resolve(strict=True)), "-boot", "order=d", "-vga", "std",
               "-nodefaults", "-object", "rng-random,id=rng0,filename=/dev/urandom",
               "-device", "virtio-rng-pci,rng=rng0", "-m", "2048M", "-smp", "4"]
    clocks, painted = [], []
    desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]
    with iso.open("rb") as image:
        print(f"{iso}: {hashlib.file_digest(image, 'sha256').hexdigest()}", flush=True)
    timeout = None
    with machine(work, "serial", command) as (vm, _):
        ui = desktop(vm, None)
        for marker in (*READY, banner):
            vm.offset = 0
            vm.expect(marker.decode(), 35)
        start = last = next_sample = time.monotonic()
        previous = 0
        with (work / "clocks.log").open("w") as log, (work / "painted.log").open("w") as frames:
            while time.monotonic() - start < seconds * 2:
                data = vm.log.read_bytes()
                now = time.monotonic()
                beats = list(HEARTBEAT.finditer(data))
                if beats and int(beats[-1][1]) > previous:
                    previous = int(beats[-1][1])
                    last = now
                    print(f"Heartbeat: {previous}s", flush=True)
                if now >= next_sample:
                    clocks.append(clock_sample(ui.screen()))
                    print(clocks[-1], file=log, flush=True)
                    next_sample = now + 28
                if b"[STRESS] DONE " in data or any(marker in data for marker in FATAL):
                    time.sleep(.5)  # capture late process or service errors
                    break
                if now - last > (30 if previous >= seconds else 90):
                    timeout = "cleanup timeout" if previous >= seconds else "heartbeat timeout"
                    break
                clients = list(CLIENT.finditer(data))
                if len(clients) > len(painted)*2:
                    tag, action = clients[len(painted)*2].groups()
                    if action != b"connected":
                        raise RuntimeError("unexpected application exit")
                    observe_client(ui, tag)
                    painted.append(tag)
                    print(tag.decode(), file=frames, flush=True)
                else:
                    time.sleep(.1)
            else:
                timeout = "whole-run timeout"
    issues = check(vm.log.read_bytes(), clocks, painted, seconds, min_cycles)
    if timeout:
        issues.append(timeout)
    if issues:
        raise SystemExit("soak: FAIL: " + "; ".join(issues))
    print(f"soak: PASS ({seconds} s, both panels, clock, {len(painted)} app cycles and clean completion)")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("iso", type=Path)
    cli.add_argument("output", type=Path, help="new directory for serial and clock evidence")
    cli.add_argument("--seconds", type=int, default=CONTROL, help="must match SOAK_SECONDS on the test ISO")
    cli.add_argument("--min-cycles", type=int, default=0, help="additional minimum verified cycles in this run")
    args = cli.parse_args()
    if args.min_cycles < 0:
        cli.error("--min-cycles must be nonnegative")
    try:
        run(args.iso, args.output, args.seconds, args.min_cycles)
    except ValueError as error:
        cli.error(str(error))
