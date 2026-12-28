#!/usr/bin/env python3
"""Compile and run a new project on a diskless, offline LoricaOS desktop."""
from pathlib import Path
import argparse
import runpy
import shutil
import tempfile
import time
from qemu_guest import qemu

Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]


def exercise(vm, ui):
    def shot(name):
        time.sleep(.55)
        return ui.screen(name)
    vm.expect("[DOCK] ready", 60)
    time.sleep(.95)
    vm.keys("esc", "alt-spc", ":editor", "ret")
    vm.expect("[EDIT] connected", 10)
    time.sleep(.6)
    vm.keys("ctrl-shift-n")
    vm.expect("[DEV] ready", 10)
    time.sleep(.4)
    vm.keys(":horizon")
    shot("wizard")
    vm.keys("ret")
    path = "/home/live/Projects/horizon"
    vm.expect("[DEV] created " + path + " template=window", 10)
    vm.expect("file=" + path + "/main.c", 10)
    shot("editor")
    vm.keys("ctrl-shift-b")
    vm.expect("[DEV] build pid=", 10)
    vm.expect("[DEV] build complete", 25)
    vm.expect("[DEV] run pid=", 8)
    time.sleep(.65)
    before = shot("first-run")
    ui.check_close(before, 849, 244, tolerance=8)
    vm.keys("spc")
    after = shot("pressed")
    def counter(p):
        return b"".join(p[3*(y*1280+455):3*(y*1280+685)] for y in range(346, 382))
    if counter(before) == counter(after):
        raise RuntimeError("The guest-built counter never changed")
    ui.click(832, 259)
    vm.expect("[DEV] program complete", 10)
    shot("console")
    vm.keys("esc")
    time.sleep(.7)
    start = vm.log.stat().st_size
    vm.keys("home", ":mistake", "ctrl-shift-b")
    vm.expect("[EDIT] saved " + path + "/main.c", 8)
    vm.expect("[DEV] diagnostic +1 " + path + "/main.c", 18)
    vm.expect("[DEV] build failed", 15)
    shot("diagnostic")
    if b"[DEV] run pid=" in vm.log.read_bytes()[start:]:
        raise RuntimeError("Failed build executed the previous app")
    ui.click(524, 560)
    vm.expect("[DEV] return " + path + "/main.c +1", 10)
    vm.expect("[EDIT] diagnostic " + path + "/main.c +1", 12)
    shot("jump")
    vm.keys("home", *(7*["right"]), *(7*["backspace"]), "ctrl-shift-b")
    vm.expect("[EDIT] saved " + path + "/main.c", 10)
    vm.expect("[DEV] build complete", 20)
    vm.expect("[DEV] run pid=", 8)
    ui.move(1006, 316)
    fixed = shot("fixed")
    ui.check_close(fixed, 849, 244, tolerance=8)
    vm.keys("esc")
    vm.expect("[DEV] program complete", 10)
    print("Build: PASS (new Glyph project, native compile, run, failed rebuild, diagnostic click, corrected relaunch)")
    vm.keys("esc")
    time.sleep(.55)
    vm.keys("ctrl-shift-n")
    vm.expect("[DEV] ready", 10)
    time.sleep(.45)
    vm.keys(":sample", "right", "ret")
    folder = "/home/live/Projects/sample"
    vm.expect("[DEV] created " + folder + " template=console", 10)
    vm.expect("file=" + folder + "/main.c", 10)
    time.sleep(.65)
    vm.keys("ctrl-shift-b")
    vm.expect("[DEV] build complete", 25)
    vm.expect("[DEV] program complete", 12)
    shot("console-app")
    print("Console template: PASS (created, built and exited successfully)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path, required=True)
    args = parser.parse_args()
    args.captures.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp, qemu(Path(tmp), "creator",
            ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
        ui = Desktop(vm, args.captures)
        try:
            exercise(vm, ui)
        except Exception:
            ui.screen("failure")
            raise
        finally:
            shutil.copyfile(vm.log, args.captures / "creator.log")
