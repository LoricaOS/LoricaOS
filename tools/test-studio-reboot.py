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
    folder = f"/home/{PRIMARY}/rebootproof"
    login(vm, PRIMARY)
    vm.keys("alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 12)
    time.sleep(.6)
    vm.keys("ctrl-n", ":rebootproof", "ret")
    vm.expect("[FILES] op=mkdir path=" + folder, 8)
    vm.keys("ret", "alt-1")
    time.sleep(.6)
    ui.check_close(ui.screen("before"), 640, 34)
    vm.keys("alt-b", "down", "ret")
    vm.expect("[PROJECTS] automatic=1", 8)
    ui.click(30, 17)
    ui.click(100, 334)
    vm.expect("[LUMEN] confirm restart", 8)
    vm.keys("tab", "ret")
    vm.expect("[PROJECTS] saved slot=8 windows=1", 10)
    vm.expect("[LUMEN] dispatch restart", 8)
    vm.expect("[AEGIS] Rebooting...", 30)
    print("Clean restart requested, session saved, kernel rebooted")
    boot = vm.offset
    # The first-login helper dismisses Welcome with Escape. On subsequent
    # boots that key would close the newly restored Files window instead.
    vm.expect("[BASTION] greeter ready", 90)
    vm.keys(":" + PRIMARY, "tab", ":" + PASSWORDS[PRIMARY], "ret")
    for marker in ("[FILES] connected", "cwd=" + folder, "desk=0 frame=0,34 640x670"):
        vm.offset = boot
        vm.expect(marker, 15)
    time.sleep(.6)
    ui.check_close(ui.screen("restored"), 640, 34)
    vm.offset = vm.log.stat().st_size
    vm.keys("ctrl-n", ":after", "ret")
    vm.expect("[FILES] op=mkdir path=" + folder + "/after", 8)
    if vm.log.read_bytes()[boot:].count(b"[PROJECTS] restored gid=") != 1:
        raise RuntimeError("Expected exactly one restored window")
    print("Restart: PASS (UEFI install, second login, left tile, new folder under restored path)")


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
