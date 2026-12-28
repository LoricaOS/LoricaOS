#!/usr/bin/env python3
"""Pin Files, use the clipboard and drag a folder on a diskless Stride preview."""
import argparse
from pathlib import Path
import runpy
import shutil
import tempfile
import time

from qemu_guest import qemu


Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]


def exercise(vm, captures):
    ui = Desktop(vm, captures)

    def shot(name):
        time.sleep(.45)
        return ui.screen(name)

    def mkdir(name, parent="/home/live"):
        vm.keys("ctrl-n", ":" + name, "ret")
        vm.expect(f"[FILES] op=mkdir path={parent}/{name}", 8)

    def select(name, action):
        vm.keys("ctrl-f", "ctrl-u", ":" + name, action)

    def tile(data):
        return b"".join(data[(y*1280+16)*3:(y*1280+128)*3] for y in range(48, 136))

    vm.expect("[DOCK] ready", 45)
    time.sleep(.8)
    vm.keys("esc")
    ui.move(1100, 660)
    empty = tile(shot("before"))
    vm.keys("alt-spc", ":files", "ctrl-p")
    shot("search")
    vm.keys("esc")
    pinned = tile(shot("pinned"))
    if sum(x != y for x, y in zip(pinned, empty)) < 2400:
        raise RuntimeError("No visible desktop shortcut")
    ui.click(72, 80)
    vm.expect("[FILES] connected 640x480 at 319,113", 10)
    time.sleep(.4)
    print("Desktop shortcut opened Files")
    mkdir("parcel")
    mkdir("tray")
    select("parcel", "tab")
    vm.keys("ctrl-c")
    select("tray", "tab")
    vm.keys("m", "up", "up", "up")
    shot("paste")
    vm.keys("ret")
    vm.expect("[FILES] op=copy from=/home/live/parcel to=/home/live/tray/parcel", 8)
    select("tray", "ret")
    select("parcel", "ret")
    mkdir("copied", "/home/live/tray/parcel")
    print("Verified paste into a folder and opened the copy")
    vm.keys("backspace", "backspace")
    select("parcel", "ret")
    mkdir("box", "/home/live/parcel")
    mkdir("letter", "/home/live/parcel")
    shot("source")
    ui.move(570, 295)
    vm.command("mouse_button 1")
    time.sleep(.15)
    ui.move(610, 293)
    vm.expect("[FILES] drag_start path=/home/live/parcel/letter", 5)
    ui.move(570, 257)
    shot("drop")
    vm.command("mouse_button 0")
    vm.expect("[FILES] op=move from=/home/live/parcel/letter to=/home/live/parcel/box/letter", 8)
    select("box", "ret")
    select("letter", "ret")
    mkdir("delivered", "/home/live/parcel/box/letter")
    shot("result")
    print("Verified drag destination and opened the moved folder")
    vm.keys("alt-w")
    vm.expect("[LUMEN] reaped pid=", 8)
    ui.move(1100, 660)
    vm.keys("alt-spc", ":files", "ctrl-p", "esc")
    if tile(shot("unpinned")) != empty:
        raise RuntimeError("Removing the shortcut did not restore the desktop")
    print("PASS desktop pin, launch, folder paste, drag, unpin and pixel restoration")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path)
    args = parser.parse_args()
    if args.captures:
        args.captures.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory() as tmp, qemu(
            Path(tmp), "files", ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
        try:
            exercise(vm, args.captures)
        finally:
            if args.captures:
                Desktop(vm, args.captures).screen("last")
                shutil.copyfile(vm.log, args.captures / "files.log")
