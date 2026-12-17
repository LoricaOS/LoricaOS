#!/usr/bin/env python3
"""Exercise Afterglow with real PS/2 input on a diskless 1280×800 desktop.

Use the autologin preview, or --session for a manual-login test image.
Pass --reduced-motion for the light, animations-off session fixture.
The only writes are to the guest RAM disk and the requested captures.
"""
import argparse
import hashlib
import json
from pathlib import Path
import runpy
import shutil
import tempfile
import time

from job_control import interrupt
from qemu_guest import qemu


Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]


def check_hover(idle, hover, reduced):
    # Follow a fully opaque patch of the Files folder, to the left of the
    # pointer. The highlight and blurred backdrop must not affect this crop.
    def patch(frame, dy):
        return b"".join(frame[(1280*y+566)*3:(1280*y+577)*3]
                        for y in range(741+dy, 755+dy))

    reference = patch(idle, 0)
    offsets = [dy for dy in range(-4, 2) if patch(hover, dy) == reference]
    if offsets != ([0] if reduced else [-3]):
        raise RuntimeError(f"Unexpected Files dock lift: matched offsets {offsets}")
    # The name bubble should appear even with motion off. Ignore the
    # pointer itself, the top bar clock and the rest of the dock.
    if all(idle[(1280*y+555)*3:(1280*y+605)*3] == hover[(1280*y+555)*3:(1280*y+605)*3]
           for y in range(675, 706)):
        raise RuntimeError("Hover did not reveal a dock label")


def exercise(vm, args):
    ui = Desktop(vm, args.captures)
    frames = {}

    def shot(name, action):
        time.sleep(.5)
        data = ui.screen(name)
        frames[name] = dict(action=action, rgb_sha256=hashlib.sha256(data).hexdigest())
        return data

    def new_folder(name, parent="/home/live"):
        vm.keys("ctrl-n", ":" + name, "ret")
        vm.expect(f"[FILES] op=mkdir path={parent}/{name}", 8)

    if args.session:
        ui.sign_in()
    else:
        vm.expect("[BASTION] autologin OK", 60)
    vm.expect("[DOCK] ready", 20)
    time.sleep(.8)
    vm.keys("esc")
    ui.move(1100, 680)
    idle = shot("desktop", "Dismiss transient panels")
    ui.move(580, 750)
    check_hover(idle, shot("hover", "Point at Files"), args.reduced_motion)
    print("Dock: PASS (hover label and expected lift)")
    ui.click(580, 750)
    vm.expect("[FILES] connected 640x480 at 319,113", 10)
    ui.move(1090, 680)
    new_folder("archive")
    new_folder("studio")
    new_folder("photos")
    new_folder("music")
    vm.keys("ctrl-b", "2", "ctrl-f", ":stud")
    shot("filter", "Duplicate the tab, choose grid and filter for studio")
    vm.keys("ret")
    new_folder("drafts", "/home/live/studio")
    vm.keys("tab")
    new_folder("work")
    vm.keys("2")
    shot("tabs", "Create work at Home without leaving studio in the other tab")
    vm.keys("tab")
    new_folder("proofs", "/home/live/studio")
    print("Files: PASS (independent tab locations, grid filter and Enter)")

    # A release off Close must cancel, not dismiss or start a drag.
    ui.move(944, 128)
    vm.command("mouse_button 1")
    ui.move(860, 214)
    vm.command("mouse_button 0")
    time.sleep(.3)
    ui.move(955, 619)
    vm.command("mouse_button 1")
    ui.move(808, 501)
    shot("resize", "Drag the Files grip to a compact size")
    vm.command("mouse_button 0")
    ui.move(1090, 680)
    compact = shot("compact", "Release at the same top left")
    ui.check_close(compact, 814, 113, tolerance=2)
    vm.keys("alt-1")
    ui.check_close(shot("left", "Tile Files left"), 640, 34)
    vm.keys("alt-3")
    ui.check_close(shot("maximized", "Maximize Files"), 1280, 34)
    vm.keys("alt-0")
    restored = shot("restored", "Restore the resized frame")
    # Same pointer position and document, excluding the clock and dock.
    if compact[70*3840:650*3840] != restored[70*3840:650*3840]:
        raise RuntimeError("Restore did not reproduce the compact window")
    vm.keys("alt-1")
    time.sleep(.45)
    vm.keys("ctrl-e", ":lake", "dot", ":txt", "ret")
    path = "/home/live/studio/lake.txt"
    vm.expect("[EDIT] connected 640x460 file=" + path, 10)
    vm.keys("alt-2")
    time.sleep(.45)
    print("Lumen: PASS (release cancellation, compact resize, both tiles and restore)")

    vm.keys(":blue", "spc", ":lake", "ret", ":blue", "spc", ":sky", "ret", "ctrl-s")
    vm.expect("[EDIT] saved " + path + " (3 lines)", 8)
    vm.keys("ctrl-f", ":blue", "tab", ":gold")
    shot("find", "Type a literal search and replacement")
    vm.keys("ctrl-b", "esc", "ctrl-z")
    # Undo to the saved bytes removes the unsaved flag, not just the dot.
    vm.keys("ctrl-alt-q")
    vm.expect("[LUMEN] confirm sign-out", 8)
    vm.keys("ret")
    vm.expect("[LUMEN] cancelled sign-out", 5)
    vm.keys("ctrl-y", "ctrl-s")
    vm.expect("[EDIT] saved " + path + " (3 lines)", 8)
    ui.move(1000, 720)
    tiled = shot("workspace", "Redo Replace All, save, and return to the tiled pair")
    ui.check_close(tiled, 640, 34)
    ui.check_close(tiled, 1280, 34)
    vm.keys("alt-grave_accent")
    gallery = shot("windows", "Switch windows without changing focus yet")
    if gallery[175*3840:275*3840] == tiled[175*3840:275*3840]:
        raise RuntimeError("Window gallery is not visible")
    vm.keys("ret")
    new_folder("gallery", "/home/live/studio")
    vm.keys("alt-m", "alt-spc", "ctrl-w", ":fil")
    shot("minimized", "Filter Windows to the minimized Files window")
    vm.keys("ret")
    time.sleep(.45)
    new_folder("restored", "/home/live/studio")
    vm.keys("alt-spc", ":editor", "ret")
    time.sleep(.45)
    vm.keys("ctrl-o", "ctrl-f", ":lake")
    shot("chooser", "Filter a shared Open dialog to lake.txt")
    vm.keys("ret", "ret")
    vm.expect("[EDIT] opened " + path + " (19 bytes)", 8)
    vm.keys("esc")
    vm.expect("[EDIT] exit", 6)
    time.sleep(.4)
    vm.keys("ctrl-t")
    vm.expect("[TERM] cwd=/home/live/studio", 8)
    vm.expect("[TERM] connected", 8)
    time.sleep(.75)
    vm.line("echo gold lake > expected")
    vm.line("echo gold sky >> expected")
    interrupt(vm, "replaced text", "diff expected lake.txt && sleep 30")
    if vm.log.read_bytes().count(b"[FILES] connected") != 1:
        raise RuntimeError("Restoring a window launched a second Files client")
    print("Editor: PASS (replace all, save-point undo, redo, filtered reopen and PTY)")
    print("Windows: PASS (gallery focus, minimize, filter, restore, no duplicate)")
    if args.captures:
        report = dict(iso_sha256=hashlib.sha256(args.iso.read_bytes()).hexdigest(),
                      display="1280x800", session=args.session,
                      reduced_motion=args.reduced_motion, frames=frames)
        (args.captures / "frames.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("iso", type=Path)
    cli.add_argument("--session", action="store_true")
    cli.add_argument("--reduced-motion", action="store_true")
    cli.add_argument("--captures", type=Path)
    args = cli.parse_args()
    if args.captures:
        args.captures.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory() as tmp, qemu(
            Path(tmp), "afterglow", ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
        try:
            exercise(vm, args)
        finally:
            if args.captures:
                shutil.copyfile(vm.log, args.captures / "afterglow.log")
