#!/usr/bin/env python3
"""Exercise Files and Archive together on the 1280×800 diskless live image."""
import argparse
from pathlib import Path
import runpy
import shutil
import tempfile
import time

from qemu_guest import qemu

workbench = runpy.run_path(str(Path(__file__).with_name("test-workbench.py")))
Desktop, keyboard = workbench["Desktop"], workbench["keyboard"]


def shell(vm, command):
    vm.keys("alt-spc", ":terminal", "ret")
    vm.expect("[TERM] connected", 12)
    time.sleep(.8)
    vm.line(command + " && exit")
    vm.expect("[TERM] exit", 15)
    time.sleep(.6)


def modified_click(vm, ui, send, key, row):
    ui.move(290, 178 + row * 38)
    # Explicit QMP transitions keep the modifier held through the click
    # even when a slow frame outlasts HMP sendkey timing.
    send("+" + key)
    time.sleep(.23)
    vm.command("mouse_button 1")
    time.sleep(.11)
    vm.command("mouse_button 0")
    time.sleep(.18)
    send("-" + key)
    time.sleep(.27)


def go(vm, path):
    vm.keys("ctrl-g", "ctrl-u")
    vm.line("/home/live" + path)
    vm.expect("[FILES] go cwd=/home/live" + path, 10)


def selection(vm, ui):
    go(vm, "/mix")
    ui.click(290, 178)
    with keyboard(vm) as send:
        modified_click(vm, ui, send, "shift", 2)
        vm.expect("[FILES] selected=3", 5)
        modified_click(vm, ui, send, "ctrl", 1)
        vm.expect("[FILES] selected=2", 5)
    vm.keys("i")
    vm.expect("[FILES] properties selected=2 folders=0 items=2 bytes=8", 6)
    time.sleep(.25)
    ui.screen("selection")
    vm.keys("esc", "ctrl-r", ":card", "ret")
    vm.expect("[FILES] batch=rename completed=2 total=2 kept=0 error=0", 8)
    vm.keys("ctrl-f", ":card", "tab", "ctrl-a")
    vm.expect("[FILES] selected=2", 5)
    vm.keys("ctrl-z")
    vm.expect("[FILES] undo count=2", 6)
    vm.keys("esc", "b")
    vm.expect("[FILES] favorites=1", 5)
    vm.keys("ctrl-a", "ctrl-c")
    vm.expect("[FILES] selected=3", 5)
    vm.expect("[FILES] clipboard batch=3 cut=0", 5)
    go(vm, "/shelf")
    vm.keys("ctrl-v")
    vm.expect("[FILES] batch=copy completed=3 total=3 kept=0 error=0", 8)
    vm.keys("ctrl-a", "ctrl-d", "tab", "ret")
    vm.expect("[FILES] batch=trash completed=3 total=3 kept=0 error=0", 8)
    vm.keys("ctrl-z")
    vm.expect("[FILES] undo count=3", 8)
    vm.keys("ctrl-a", "ctrl-x")
    vm.expect("[FILES] clipboard batch=3 cut=1", 5)
    vm.keys("backspace", "ctrl-v")
    vm.expect("[FILES] batch=move completed=3 total=3 kept=0 error=0", 8)
    vm.keys("ctrl-z")
    vm.expect("[FILES] undo count=3", 8)
    vm.keys("ctrl-f", ":shelf", "tab", "i")
    vm.expect("[FILES] properties selected=1 folders=1 items=4 bytes=12", 6)
    time.sleep(.25)
    ui.screen("folder-size")
    vm.keys("ret")
    ui.click(69, 293)  # First favorite in the snapped sidebar.
    vm.keys("b")
    vm.expect("[FILES] favorites=0", 5)
    print("Files PASS (modifier clicks, rename, undo, copy, move, Trash, recursive size, favorites)")


def archives(vm, ui):
    for kind, suffix, output in (("zip", "zip", "zip"), ("tar", "tar.gz", "tar")):
        go(vm, "")
        vm.keys("ctrl-f", "ctrl-u", ":mix", "tab", "up", "up")
        vm.keys("ctrl-shift-p", ":create", "spc", ":" + kind, "ret")
        time.sleep(.35)
        ui.screen("create-" + kind)
        vm.keys("ret")
        path = "/home/live/mix." + suffix
        vm.expect("[ARCHIVE] complete files=3 bytes=12 path=" + path, 15)
        time.sleep(.95)
        vm.keys("ctrl-l", "ctrl-f", "ctrl-u", ":mix", "dot", ":" + kind, "tab", "ret")
        vm.expect("[ARCHIVE] browsing items=4 path=" + path, 12)
        time.sleep(.4)
        ui.screen("browse-" + kind)
        if kind == "zip":
            ui.move(434, 327)  # mix/b
            vm.command("mouse_button 1")
            time.sleep(.17)
            ui.move(401, 327)
            ui.move(285, 327)
            ui.screen("drag")
            vm.command("mouse_button 0")
            vm.expect("[FILES] extract entry=mix/b dir=/home/live", 8)
            vm.expect("[ARCHIVE] complete files=1 bytes=4 path=/home/live", 15)
            time.sleep(.95)
            ui.click(650, 550)  # Close the still-open Archive viewer.
            print("Archive PASS (drag one ZIP member to Files)")
        else:
            vm.keys("esc")
        time.sleep(.8)
        vm.keys("ctrl-shift-p", ":extract", "spc", ":archive", "ret")
        time.sleep(.4)
        vm.keys("ctrl-u", ":" + output, "ret")
        vm.expect("[ARCHIVE] complete files=3 bytes=12 path=/home/live/" + output, 15)
        time.sleep(.9)
        print(f"Archive PASS (create, open, extract .{suffix})")


def run(iso, out, only):
    out.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory() as tmp, qemu(
            Path(tmp), "files", ["-cdrom", str(iso.resolve()), "-boot", "order=d",
                                 "-qmp", "unix:keys,server=on,wait=off"]) as vm:
        ui = Desktop(vm, out)
        try:
            vm.expect("[BASTION] autologin OK", 60)
            vm.expect("[DOCK] ready", 20)
            time.sleep(.95)
            vm.keys("esc")
            time.sleep(.55)
            shell(vm, "mkdir mix && mkdir shelf && cd mix && echo a > a && echo bbb > b && echo ccccc > c")
            vm.keys("alt-spc", ":files", "ret")
            vm.expect("[FILES] connected", 10)
            time.sleep(.7)
            vm.keys("alt-1")
            time.sleep(.7)
            ui.check_close(ui.screen("snapped"), 640, 34)
            verify = []
            if only != "archives":
                selection(vm, ui)
                verify += ["shelf"]
            if only != "selection":
                archives(vm, ui)
                verify += ["zip/mix", "tar/mix"]
            checks = [f"diff mix/{f} {d}/{f}" for d in verify for f in "abc"]
            if only != "selection":
                checks.append("diff mix/b b")
            shell(vm, " && ".join(checks))
            print("Contents PASS (guest diff verified each destination file)")
        except Exception:
            ui.screen("failure")
            raise
        finally:
            shutil.copyfile(vm.log, out / "guest.log")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path, required=True)
    parser.add_argument("--only", choices=["selection", "archives"])
    args = parser.parse_args()
    run(args.iso, args.captures, args.only)
