#!/usr/bin/env python3
"""Verify opt-in project restoration across two distinct live desktop logins.

The two logins share the guest's disposable writable live root. No backing
disk, host folders or network are attached. This does not test a cold boot.
"""
import argparse
from pathlib import Path
import re
import runpy
import shutil
import tempfile
import time

from qemu_guest import qemu

Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]


def checkpoint(vm, args):
    """Update a kept draft by typing, with no second Keep command.

    Undo to clean releases the tab at close while retaining the user's
    explicit checkpoint. The restored text must include the automatic update.
    A separate installed test covers an interrupted desktop and cold boot.
    """
    ui = Desktop(vm, args.captures)
    vm.expect("[BASTION] autologin OK", 60)
    vm.expect("[DOCK] ready", 20)
    time.sleep(.9)
    vm.keys("esc", "alt-spc", ":editor", "ret")
    vm.expect("[EDIT] connected", 12)
    time.sleep(.6)
    vm.keys("ctrl-n", ":re", "ctrl-d")
    vm.expect("[EDIT] draft kept", 8)
    vm.keys(":covered")
    vm.expect("[EDIT] recovery checkpoint tab=2 bytes=9", 10)
    ui.screen("checkpoint")
    vm.keys(*(["ctrl-z"] * 9), "esc")
    vm.expect("[EDIT] exit", 10)
    time.sleep(.6)
    vm.keys("alt-spc", ":editor", "ret")
    vm.expect("[EDIT] recovery offered", 12)
    vm.expect("[EDIT] connected", 10)
    time.sleep(.6)
    ui.screen("offer")
    vm.keys("left", "ret")
    vm.expect("[EDIT] restored unsaved", 6)
    time.sleep(.4)
    ui.screen("recovered")
    vm.keys("ctrl-s", "ctrl-u")
    vm.line("copy.txt")
    vm.expect("[EDIT] saved /home/live/copy.txt", 8)
    vm.keys("esc")
    vm.expect("[EDIT] exit", 8)
    time.sleep(.6)
    vm.keys("alt-spc", ":terminal", "ret")
    vm.expect("[TERM] connected", 10)
    time.sleep(.7)
    vm.line("printf recovered > expected && diff copy.txt expected && exit")
    vm.expect("[TERM] exit", 12)
    print("Editor: PASS (automatic checkpoint, untitled tab, recovery offer, restored bytes)")


def exercise(vm, args):
    ui = Desktop(vm, args.captures)
    folder = "/home/live/resume"

    def shot(name):
        time.sleep(.65)
        return ui.screen(name)

    vm.expect("[BASTION] autologin OK", 60)
    vm.expect("[DOCK] ready", 20)
    time.sleep(.9)
    vm.keys("esc", "alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 12)
    time.sleep(.6)
    vm.keys("ctrl-n", ":resume", "ret")
    vm.expect("[FILES] op=mkdir path=" + folder, 8)
    vm.keys("ret", "ctrl-n", ":inside", "ret")
    vm.expect("[FILES] op=mkdir path=" + folder + "/inside", 8)
    vm.keys("alt-1")
    ui.check_close(shot("files-left"), 640, 34)
    if not args.files_only:
        vm.keys("ctrl-e", ":draft", "ret")
        vm.expect("[EDIT] connected", 12)
        time.sleep(.6)
        vm.keys(":saved", "ctrl-s")
        vm.expect("[EDIT] saved " + folder + "/draft (1 lines)", 8)
        vm.keys("alt-2")
        ui.check_close(shot("editor-right"), 1280, 34)
        vm.keys("alt-p", "ctrl-t")
        vm.expect("[TERM] cwd=" + folder, 10)
        vm.expect("[TERM] connected", 8)
        time.sleep(.7)
        vm.keys("alt-j", "2", "m")
    shot("before")
    vm.keys("alt-b", "down", "ret")
    vm.expect("[PROJECTS] automatic=1", 8)
    print("Reopen at login enabled")
    vm.keys("ctrl-alt-q")
    vm.expect("[LUMEN] confirm sign-out", 8)
    vm.keys("tab", "ret")
    count = 1 if args.files_only else 3
    vm.expect(f"[PROJECTS] saved slot=8 windows={count}", 10)
    vm.expect("[LUMEN] signed out", 10)
    vm.expect("[BASTION] session ended", 10)
    vm.expect("[BASTION] greeter ready", 15)
    shot("signed-out")
    print("Clean session ended at the greeter")

    # Never let first-session messages satisfy any second-session expectation.
    # Panel startup and app presentation order vary with scheduling.
    restart = vm.offset
    vm.keys(":live", "tab", ":live", "ret")
    markers = ["[LUMEN] ready", "[SHELL] ready", "[DOCK] ready",
               "[FILES] connected", "cwd=" + folder, "desk=0 frame=0,34 640x670"]
    if not args.files_only:
        markers += ["[EDIT] opened " + folder + "/draft (5 bytes)",
                    "desk=0 frame=640,34 640x670", "[TERM] cwd=" + folder, "desk=1 frame="]
    for marker in markers:
        vm.offset = restart
        vm.expect(marker, 20)
    restored = shot("restored")
    ui.check_close(restored, 640, 34)
    if not args.files_only:
        ui.check_close(restored, 1280, 34)
    log = vm.log.read_bytes()[restart:]
    if len(re.findall(rb"\[PROJECTS\] restored gid=", log)) != count:
        raise RuntimeError("Missing or duplicate restored window")
    ui.click(310, 50)
    vm.keys("ctrl-n", ":after", "ret")
    vm.expect("[FILES] op=mkdir path=" + folder + "/after", 8)
    print("Files: PASS (restored location and left tile)")
    if not args.files_only:
        vm.keys("alt-j", "2", "ret")
        shot("terminal")
        vm.line("printf saved > expected && diff draft expected && exit")
        vm.expect("[TERM] exit", 10)
        print("Terminal: PASS (second desk, cwd and exact saved text)")
        vm.keys("alt-j", "1", "ret")
        shot("documents")
        ui.click(900, 50)
        vm.keys("ctrl-s")
        vm.expect("[EDIT] saved " + folder + "/draft (1 lines)", 8)
        print("Editor: PASS (saved document reopened and writable in right tile)")
    if b"VIGIL-ERROR" in vm.log.read_bytes() or b"PANIC" in vm.log.read_bytes():
        raise RuntimeError("Guest service failure")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--checkpoint", action="store_true", help="test automatic draft restoration instead")
    mode.add_argument("--files-only", action="store_true", help="exercise one tiled Files window")
    args = parser.parse_args()
    if not args.iso.is_file():
        parser.error("expected an autologin live desktop ISO")
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp, qemu(
            Path(tmp), "resume", ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
        try:
            if args.checkpoint:
                checkpoint(vm, args)
            else:
                exercise(vm, args)
        except Exception:
            if args.captures:
                Desktop(vm, args.captures).screen("failure")
            raise
        finally:
            if args.captures:
                shutil.copyfile(vm.log, args.captures / "resume.log")
