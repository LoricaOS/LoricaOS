#!/usr/bin/env python3
"""Exercise the v2 Studio desktop on a fresh 1280×800 diskless live image."""
import argparse
from pathlib import Path
import runpy
import shutil
import tempfile
import time

from qemu_guest import qemu

Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]


def capture(vm, ui):
    vm.keys("alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 10)
    time.sleep(.65)
    vm.keys("alt-s")
    vm.expect("[LUMEN] screenshot picker", 6)
    vm.keys("w")
    time.sleep(.4)
    ui.screen("window-capture")
    vm.keys("c")
    vm.expect("[LUMEN] screenshot saved 642x512", 10)
    vm.expect("copied=1 path=/home/live/Pictures/screenshots/", 3)
    vm.keys("ctrl-v")
    vm.expect("[FILES] op=copy", 8)
    vm.expect(" to=/home/live/screenshot-", 3)
    time.sleep(.4)
    ui.screen("pasted-image")
    vm.keys("alt-s", "r", "m")
    time.sleep(.4)
    ui.move(444, 290)
    vm.command("mouse_button 1")
    time.sleep(.15)
    vm.command("mouse_move 94 44")
    time.sleep(.24)
    vm.command("mouse_button 0")
    time.sleep(.4)
    ui.screen("region")
    vm.keys("ret")
    vm.expect("screenshot saved 640x400 marks=1", 8)
    vm.keys("alt-v", ":image")
    vm.expect("clipboard opened items=", 5)
    vm.keys("ctrl-p")
    vm.expect("clipboard pinned=1", 5)
    time.sleep(.3)
    ui.screen("clipboard")
    vm.keys("ret")
    vm.expect("clipboard recalled kind=Image", 5)
    print("Capture and clipboard PASS (window to Files, region mark, pin, search and recall)")


def inbox(vm, ui):
    vm.keys("alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 10)
    time.sleep(.65)
    vm.keys("alt-s", "w", "c")
    vm.expect("copied=1 path=/home/live/Pictures/screenshots/", 8)
    vm.keys("ctrl-v")
    vm.expect(" to=/home/live/screenshot-", 8)
    time.sleep(.8)
    ui.click(1161, 15)
    time.sleep(.35)
    ui.screen("inbox")
    ui.click(1060, 118)
    vm.expect("[FILES] reveal=/home/live/screenshot-", 8)
    time.sleep(.6)
    ui.screen("revealed-copy")
    ui.click(1161, 15)
    ui.click(1070, 196)
    vm.expect("[FILES] reveal=/home/live/Pictures/screenshots/screenshot-", 8)
    time.sleep(.4)
    ui.screen("revealed-original")
    print("Inbox PASS (different actions reveal the copy and original screenshot)")


def desks(vm, ui):
    background = ui.screen("empty")
    vm.keys("alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 10)
    time.sleep(.6)
    vm.keys("alt-4")
    time.sleep(.75)
    ui.check_close(ui.screen("quarter"), 640, 34)
    vm.keys("alt-j", "2", "r", ":music", "ret")
    time.sleep(.4)
    ui.screen("desks")
    vm.keys("m")
    time.sleep(.85)

    def body(p):
        return p[75*3840:350*3840]
    if body(ui.screen("sent-away")) != body(background):
        raise RuntimeError("The window did not move to a different desk")
    vm.keys("alt-j", "2", "ret")
    time.sleep(.75)
    ui.check_close(ui.screen("moved"), 640, 34)
    vm.keys("ctrl-n", ":ondesk", "ret")
    vm.expect("[FILES] op=mkdir path=/home/live/ondesk", 8)
    vm.keys("alt-0")  # Only a floating window is offered as a tile partner.
    time.sleep(.55)
    vm.keys("alt-spc", ":editor", "ret")
    vm.expect("[EDIT] connected", 10)
    time.sleep(.6)
    vm.keys("alt-1", "alt-h")
    time.sleep(.8)
    frame = ui.screen("pair")
    ui.check_close(frame, 640, 34)
    ui.check_close(frame, 1280, 34)
    vm.keys("alt-9")
    time.sleep(.75)
    frame = ui.screen("adjusted")
    ui.check_close(frame, 1280, 34)
    ui.check_close(frame, 1280-1280//3, 34, tolerance=2)
    print("Desks PASS (quarter, move, switch, focused folder creation, pairing, split)")


def search(vm, ui):
    vm.keys("alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 10)
    time.sleep(.5)
    vm.keys("ctrl-n", ":cosmos", "ret")
    vm.expect("[FILES] op=mkdir path=/home/live/cosmos", 8)
    vm.keys("ret", "ctrl-n", ":orbits", "ret")
    vm.expect("[FILES] op=mkdir path=/home/live/cosmos/orbits", 8)
    vm.keys("alt-w")
    vm.expect("[FILES] exit", 8)
    time.sleep(.4)
    vm.keys("alt-spc", ":orbits")
    time.sleep(.6)
    ui.screen("search")
    vm.keys("ret")
    vm.expect("cwd=/home/live/cosmos/orbits", 8)
    vm.keys("alt-spc", ":wallpaper")
    time.sleep(.35)
    ui.screen("settings-result")
    vm.keys("ret")
    vm.expect("[SETTINGS] page=Appearance", 8)
    vm.keys("alt-spc", "1", "2", "shift-8", "shift-9", "4", "shift-equal", "3", "shift-0")
    time.sleep(.35)
    ui.screen("calculator")
    vm.keys("ret")
    vm.expect("[FINDER] result=84", 6)
    vm.keys("alt-v", "8", "4", "ret")
    vm.expect("clipboard recalled kind=Text bytes=2", 6)
    vm.keys("alt-w")
    vm.expect("[SETTINGS] exit", 10)
    time.sleep(.6)
    path = "/home/live/cosmos/orbits/neptune.txt"
    vm.keys("ctrl-e", ":neptune", "dot", ":txt", "ret")
    vm.expect("[EDIT] connected", 10)
    time.sleep(.55)
    vm.keys(":lumen", "ctrl-s")
    vm.expect("[EDIT] saved " + path, 8)
    vm.keys("esc")
    vm.expect("[EDIT] exit", 8)
    time.sleep(.5)
    vm.keys("alt-spc", ":neptune")
    time.sleep(.55)
    ui.screen("show-document")
    vm.keys("ctrl-o")
    vm.expect("[FILES] reveal=" + path, 10)
    time.sleep(.6)
    if b"[EDIT] connected" in vm.log.read_bytes()[vm.offset:]:
        raise RuntimeError("Reveal unexpectedly opened the document")
    vm.keys("alt-spc", ":neptune")
    time.sleep(.55)
    vm.keys("ret")
    vm.expect("[EDIT] opened " + path + " (5 bytes)", 10)
    print("Finder PASS (folder, settings, arithmetic, clipboard, file reveal and open)")


def levels(vm, ui):
    normal = ui.screen("normal")
    vm.keys("alt-f1")
    vm.expect("[LEVEL] volume=0", 5)
    time.sleep(.35)
    ui.screen("mute")
    vm.keys("alt-f1")
    vm.expect("[LEVEL] volume=", 5)
    vm.keys("alt-f5", "alt-f5")
    vm.expect("[LEVEL] dim=14", 5)
    time.sleep(.35)
    dim = ui.screen("dimming")
    sample = slice(230*3840, 300*3840)
    if sum(dim[sample]) >= sum(normal[sample])*.9:
        raise RuntimeError("The frame did not dim")
    vm.keys("alt-f6", "alt-f6")
    vm.expect("[LEVEL] dim=0", 5)
    time.sleep(1.8)
    if normal[sample] != ui.screen("restored")[sample]:
        raise RuntimeError("Dimming left a change in the underlying wallpaper")
    print("Levels PASS (mute, restore, dim and compare framebuffer bytes)")


def projects(vm, ui):
    vm.keys("alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 10)
    time.sleep(.7)
    vm.keys("ctrl-n", ":garden", "ret", "ret", "alt-1")
    vm.expect("[FILES] op=mkdir path=/home/live/garden", 8)
    time.sleep(.55)
    vm.keys("alt-b", ":mygarden")
    time.sleep(.45)
    ui.screen("name-project")
    vm.keys("ret")
    vm.expect("[PROJECTS] saved slot=0 windows=1", 6)
    vm.keys("alt-w")
    vm.expect("[FILES] exit", 8)
    time.sleep(.5)
    vm.keys("alt-b")
    time.sleep(.4)
    ui.screen("projects")
    vm.keys("ret")
    vm.expect("cwd=/home/live/garden", 10)
    vm.expect("[PROJECTS] restored", 8)
    time.sleep(.85)
    ui.check_close(ui.screen("restored-project"), 640, 34)
    vm.keys("ctrl-n", ":proof", "ret")
    vm.expect("[FILES] op=mkdir path=/home/live/garden/proof", 8)
    vm.keys("ctrl-shift-p", ":open", "spc", ":folder", "ret")
    vm.expect("[TERM] cwd=/home/live/garden", 10)
    time.sleep(.8)
    ui.screen("folder-project")
    # A shell can move independently from the folder it launched in.
    ui.click(881, 326)
    vm.line("cd proof")
    time.sleep(.8)
    vm.keys("alt-b", ":fresh", "ret")
    vm.expect("[PROJECTS] saved slot=1 windows=2", 8)
    time.sleep(.5)
    vm.offset = restore = vm.log.stat().st_size
    vm.keys("alt-b", ":fresh", "ret")
    for marker in ("[TERM] cwd=/home/live/garden/proof", "cwd=/home/live/garden\r",
                   "desk=3 frame=640,34 640x670", "desk=3 frame=0,34 640x670"):
        vm.offset = restore
        vm.expect(marker, 12)
    time.sleep(.6)
    ui.screen("cwd-restored")
    vm.keys("alt-b", ":fresh", "ctrl-d", "ctrl-d")
    vm.expect("[PROJECTS] forgot slot=1", 8)
    print("Projects PASS (single and paired windows, geometry, changed shell folder, forget)")


def run(iso, out, check):
    out.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory() as tmp, qemu(
            Path(tmp), check.__name__, ["-cdrom", str(iso.resolve()), "-boot", "order=d"]) as vm:
        ui = Desktop(vm, out)
        try:
            vm.expect("[BASTION] autologin OK", 60)
            vm.expect("[DOCK] ready", 20)
            time.sleep(.9)
            vm.keys("esc")
            time.sleep(.6)
            check(vm, ui)
        except Exception:
            ui.screen("failure")
            raise
        finally:
            shutil.copyfile(vm.log, out / "guest.log")


if __name__ == "__main__":
    checks = {fn.__name__: fn for fn in (capture, desks, search, levels, projects, inbox)}
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path, required=True)
    parser.add_argument("--only", choices=checks)
    args = parser.parse_args()
    if not args.iso.is_file():
        parser.error("expected a live LoricaOS image")
    for name, check in checks.items():
        if not args.only or args.only == name:
            run(args.iso, args.captures / name, check)
