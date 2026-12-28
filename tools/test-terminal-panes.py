#!/usr/bin/env python3
"""Exercise Terminal tabs, PTY input, shell exit and Projects in a diskless live VM."""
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

    def layout(tabs, active, panes, side, folder):
        vm.expect(f"[TERM] tabs={tabs} active={active} panes={panes} side={side} cwd={folder}\r", 10)
        time.sleep(.45)

    vm.expect("[BASTION] autologin OK", 60)
    vm.expect("[DOCK] ready", 20)
    time.sleep(.9)
    vm.keys("esc", "alt-spc", ":terminal", "ret")
    vm.expect("[TERM] connected", 12)
    time.sleep(.7)
    vm.line("cd /usr")
    time.sleep(.6)
    vm.keys("ctrl-shift-s")
    layout(1, 1, 2, 2, "/usr")
    vm.line("cd share")
    time.sleep(.6)
    vm.keys("ctrl-shift-n")
    layout(2, 2, 1, 1, "/usr/share")
    vm.line("cd /")
    time.sleep(.6)
    vm.keys("ctrl-shift-j")
    layout(2, 1, 2, 2, "/usr/share")
    vm.keys("ctrl-shift-e")
    layout(2, 1, 2, 1, "/usr")
    vm.line("pwd")
    vm.keys("ctrl-shift-e")
    layout(2, 1, 2, 2, "/usr/share")
    vm.line("pwd")
    time.sleep(.5)
    ui.screen("split")
    vm.keys("alt-b", ":shells", "ret")
    vm.expect("[PROJECTS] saved slot=0 windows=1", 8)
    time.sleep(.5)
    vm.keys("alt-w")
    vm.expect("[TERM] exit", 10)
    print("Terminal tabs, inherited folders and separate interactive PTYs passed")
    time.sleep(.6)

    vm.keys("alt-b", ":shells", "ret")
    layout(2, 1, 2, 2, "/usr/share")
    vm.expect("[TERM] connected", 8)
    time.sleep(.65)
    ui.screen("restored")
    # Check real shell working directories, not only the saved state.
    vm.line("cd ..")
    time.sleep(.6)
    vm.keys("ctrl-shift-e")
    layout(2, 1, 2, 1, "/usr")
    vm.line("cd ..")
    time.sleep(.6)
    vm.keys("ctrl-shift-e")
    layout(2, 1, 2, 2, "/usr")
    vm.keys("ctrl-shift-k")
    layout(2, 2, 1, 1, "/")
    vm.line("cd home")
    time.sleep(.6)
    vm.keys("ctrl-shift-j")
    layout(2, 1, 2, 2, "/usr")
    vm.line("exit")
    layout(2, 1, 1, 1, "/")
    vm.keys("ctrl-shift-w")
    layout(1, 1, 1, 1, "/home")
    ui.screen("survivor")
    vm.line("exit")
    vm.expect("[TERM] exit", 10)
    log = vm.log.read_bytes()
    if b"PANIC" in log or b"VIGIL-ERROR" in log:
        raise RuntimeError("Guest service failure")
    if log.count(b"[TERM] shell reaped pid=") != 6:
        raise RuntimeError("Not all six PTY shells were collected")
    print("Projects restored all folders and focus. Shell exit, close and PTY cleanup passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path)
    args = parser.parse_args()
    if not args.iso.is_file():
        parser.error("expected an autologin live desktop ISO")
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp, qemu(
            Path(tmp), "panes", ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
        try:
            exercise(vm, args.captures)
        except Exception:
            if args.captures:
                Desktop(vm, args.captures).screen("failure")
            raise
        finally:
            if args.captures:
                shutil.copyfile(vm.log, args.captures / "panes.log")
