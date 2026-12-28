#!/usr/bin/env python3
"""Exercise session restoration after a guest-initiated restart of a temporary UEFI install."""
import argparse
from pathlib import Path
import runpy
import time

from session_accounts import PASSWORDS, PRIMARY, installed_primary, installer

Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]
login = runpy.run_path(str(Path(__file__).with_name("test-draft-recovery.py")))["login"]


def exercise(vm, captures):
    ui = Desktop(vm, captures)
    folder = f"/home/{PRIMARY}/Projects/horizon"
    login(vm, PRIMARY)
    vm.keys("alt-spc", ":new", "ret")
    vm.expect("[DEV] ready", 12)
    time.sleep(.6)
    vm.keys(":horizon", "ret")
    vm.expect("[DEV] created " + folder + " template=window", 10)
    vm.expect("file=" + folder + "/main.c", 10)
    time.sleep(.7)
    vm.keys("alt-1")
    time.sleep(.6)
    vm.keys("alt-spc", ":terminal", "ret")
    vm.expect("[TERM] connected", 12)
    time.sleep(.7)
    vm.keys("alt-2", ":cd", "spc", "shift-p", ":rojects", "slash", ":horizon", "ret")
    time.sleep(.95)
    vm.keys("ctrl-shift-s")
    layout = "[TERM] tabs=1 active=1 panes=2 side=2 cwd=" + folder
    vm.expect(layout, 10)
    time.sleep(.8)
    ui.screen("before")
    vm.keys("alt-b", "down", "ret")
    vm.expect("[PROJECTS] automatic=1", 8)
    ui.click(30, 17)
    ui.click(100, 334)
    vm.expect("[LUMEN] confirm restart", 8)
    vm.keys("tab", "ret")
    vm.expect("[PROJECTS] saved slot=8 windows=2", 10)
    vm.expect("[LUMEN] dispatch restart", 8)
    vm.expect("[AEGIS] Rebooting...", 30)
    print("Clean restart requested, session saved, kernel rebooted")
    boot = vm.offset
    # The first-login helper dismisses Welcome with Escape. On subsequent
    # boots that key would close the newly restored project instead.
    vm.expect("[BASTION] greeter ready", 90)
    vm.keys(":" + PRIMARY, "tab", ":" + PASSWORDS[PRIMARY], "ret")
    for marker in (layout, "[EDIT] opened " + folder + "/main.c", "desk=0 frame=0,34 640x670",
                   "desk=0 frame=640,34 640x670"):
        vm.offset = boot
        vm.expect(marker, 35)
    time.sleep(.9)
    ui.check_close(ui.screen("restored"), 640, 34)
    vm.offset = vm.log.stat().st_size
    ui.click(205, 227)
    vm.keys("ctrl-shift-b")
    vm.expect("[DEV] build pid=", 10)
    vm.expect("[DEV] build complete", 25)
    vm.expect("[DEV] run pid=", 8)
    time.sleep(.85)
    ui.check_close(ui.screen("rebuilt"), 849, 244, tolerance=8)
    vm.keys("spc", "esc")
    vm.expect("[DEV] program complete", 10)
    if vm.log.read_bytes()[boot:].count(b"[PROJECTS] restored gid=") != 2:
        raise RuntimeError("Expected exactly two restored windows")
    print("Restart: PASS (UEFI install, project, split shells, second login, both tiles, rebuild and launch)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for item in ("iso", "code", "vars"):
        parser.add_argument(item, type=Path)
    parser.add_argument("--captures", type=Path, required=True)
    opts = parser.parse_args()
    opts.captures.mkdir(parents=True, exist_ok=True)
    with installed_primary(opts.iso, opts.code, opts.vars, desktop=True, captures=opts.captures) as (work, args):
        with installer["boot"](work, args, False, power=True) as guest:
            exercise(guest, opts.captures)
