#!/usr/bin/env python3
"""Open, exercise and close the bundled apps on a diskless 1280x800 live desktop.

Uses live autologin, with no network adapter. Retains serial output and
native PPM screenshots in a new directory supplied with --captures.
"""
import argparse
import hashlib
from pathlib import Path
import re
import runpy
import time

from qemu_guest import qemu

Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]

# The resident panels, Applications launcher and live installer have their
# own workflows. Run's bundle count below includes the installer.
APPS = (
    ("calculator", "CALC"), ("calendar", "CAL"), ("filemanager", "FILES"),
    ("editor", "EDIT"), ("imageviewer", "IMG"), ("netman", "NETMAN"),
    ("settings", "SETTINGS"), ("sysmon", "SYSMON"), ("terminal", "TERM"),
    ("tunes", "TUNES"), ("video", "VIDEO"), ("run", "RUN"),
    ("disk-utility", "DISKS"), ("ipconfig", "IPCONFIG"),
)
# These in-tree clients report readiness without geometry or exit messages.
UTILITIES = {"DISKS": ("ready=0", 768, 504), "IPCONFIG": ("ready adapter=0", 684, 432)}
READY = ("[BASTION] autologin OK", "[LUMEN] ready", "[SHELL] ready", "[DOCK] ready")


def check_window(ui, app, tag, log, frame, desktop):
    if tag in UTILITIES:
        _, width, height = UTILITIES[tag]
    else:
        size = re.search(rf"\[{tag}\] connected (\d+)x(\d+)", log)
        if not size:
            raise RuntimeError(f"{app} did not report its client size")
        width, height = map(int, size.groups())
    if not (100 <= width <= 1278 and 100 <= height <= 638):
        raise RuntimeError(f"{app} does not fit the work area: {width}x{height}")

    # Lumen centers the decorated window between the 34px bar and 96px dock.
    left = (1280-width)//2
    top = 34 + (800-34-96-height-32)//2
    ui.check_close(frame, left+width+1, top)
    # Exclude all decorations and the pointer. Require both a substantial
    # change from the wallpaper and sharp edges inside the client: a flat
    # panel, even with a blurred backdrop, is not a painted application.
    def sample(pixels):
        return b"".join(pixels[3*(y*1280+left+8)+1:3*(y*1280+left+width-8):3]
                        for y in range(top+31+8, top+31+height-8, 2))

    body = sample(frame)
    changed = sum(abs(a-b) > 14 for a, b in zip(body, sample(desktop)))
    edges = sum(abs(a-b) > 80 for a, b in zip(body, body[2:]))
    if changed < len(body)//2 or edges < 400:
        raise RuntimeError(f"{app} appears blank ({changed} changed samples, {edges} edges)")


def interact(ui, app, tag, frame):
    vm = ui.vm
    if tag == "CALC":
        vm.keys(":128", "shift-8", ":24", "ret")
    elif tag == "CAL":
        vm.keys("right")
    elif tag == "FILES":
        vm.keys("ctrl-n", ":studio", "ret")
        vm.expect("[FILES] op=mkdir path=/home/live/studio", 6)
    elif tag == "EDIT":
        vm.keys(":lorica", "ctrl-s")
        vm.expect("[EDIT] saved /home/live/untitled.txt", 6)
    elif tag in ("IMG", "VIDEO", "TUNES"):
        vm.keys("ctrl-o")
        vm.expect(f"[{tag}] chooser", 6)
        if tag == "IMG":
            vm.line("/apps/calendar/icon.png")
            vm.expect("[IMG] finished ", 8)
            vm.keys("r")
            vm.expect("[IMG] rotated ", 6)
    elif tag == "SETTINGS":
        vm.keys("down")
        vm.expect("[SETTINGS] page=Desktop & Dock", 6)
    elif tag == "SYSMON":
        vm.keys("2")
        vm.expect("[SYSMON] services", 6)
    elif tag == "TERM":
        vm.line("pwd")
    elif tag == "RUN":
        vm.keys(":calc")
    else:
        return
    time.sleep(.4)
    after = ui.screen(app + "-action")
    # Skip the clock, dock and menus. A blinking terminal cursor alone
    # should not count as visible evidence of a response.
    area = slice(80*3840, 670*3840, 3)
    if sum(abs(a-b) > 32 for a, b in zip(frame[area], after[area])) < 350:
        raise RuntimeError(f"{app} did not visibly respond")
    if tag in ("VIDEO", "TUNES"):
        vm.keys("esc")
        time.sleep(.35)


def exercise(ui, app, tag, desktop):
    vm = ui.vm
    start = vm.offset = vm.log.stat().st_size
    query = "disk" if app == "disk-utility" else app
    vm.keys("alt-spc", ":" + query, "ret")
    vm.expect(f"[LUMEN] spawned={app} pid=", 10)
    marker = UTILITIES[tag][0] if tag in UTILITIES else "connected "
    vm.expect(f"[{tag}] {marker}", 10)
    spawned = re.search(rf"\[LUMEN\] spawned={app} pid=(\d+) attempt=(\d+)",
                        vm.log.read_bytes()[start:].decode(errors="replace"))
    if not spawned:
        raise RuntimeError(f"Missing launch identity for {app}")
    pid, attempt = spawned.groups()
    vm.offset = start
    vm.expect(f"[LUMEN] first frame attempt={attempt} gid=", 10)
    time.sleep(.55)
    frame = ui.screen(app)
    log = vm.log.read_bytes()[start:].decode(errors="replace")
    if tag == "RUN" and not re.search(rf"\bapps={len(APPS)+1}\b", log):
        raise RuntimeError("Unexpected bundle count. Check the sweep against /apps.")
    check_window(ui, app, tag, log, frame, desktop)
    interact(ui, app, tag, frame)

    vm.offset = vm.log.stat().st_size
    vm.keys("alt-w")
    if tag not in UTILITIES:
        vm.expect(f"[{tag}] exit", 8)
    vm.expect(f"[LUMEN] reaped pid={pid} attempt={attempt}", 8)
    # Ignore the live clock and dock. The full workspace should be restored.
    for _ in range(12):
        time.sleep(.15)
        if ui.screen()[40*3840:700*3840] == desktop[40*3840:700*3840]:
            break
    else:
        raise RuntimeError(f"Desktop did not return after closing {app}")
    print(f"{app}: PASS (first frame, visible controls, Alt+W, reaped pid={pid})", flush=True)


def run(iso, captures):
    captures.mkdir(parents=True, exist_ok=False)
    with iso.open("rb") as image:
        print(f"{iso}: {hashlib.file_digest(image, 'sha256').hexdigest()}", flush=True)
    with qemu(captures, "bundles", ["-cdrom", str(iso.resolve()), "-boot", "order=d"]) as vm:
        ui = Desktop(vm, captures)
        for marker in READY:
            vm.offset = 0  # the two panels can start in either order
            vm.expect(marker, 60)
        try:
            time.sleep(.65)
            vm.keys("esc")  # dismiss Welcome
            time.sleep(.45)
            ui.move(1200, 650)
            desktop = ui.screen("desktop")
            for app, tag in APPS:
                exercise(ui, app, tag, desktop)
            log = vm.log.read_text(errors="replace")
            if any(log.count(marker) != 1 for marker in READY):
                raise RuntimeError("Unexpected session or panel restart")
            for failure in ("PANIC", "VIGIL-ERROR", "compositor connection lost", "[TERM] pty failed"):
                if failure in log:
                    raise RuntimeError(f"Guest reported {failure}")
        except RuntimeError:
            ui.screen("failure")
            raise
    print(f"PASS: {len(APPS)} bundles in one desktop session")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path, required=True)
    args = parser.parse_args()
    try:
        run(args.iso, args.captures)
    except (RuntimeError, OSError) as error:
        raise SystemExit(f"bundles: FAIL: {error}")
