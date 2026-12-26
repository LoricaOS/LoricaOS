#!/usr/bin/env python3
"""Keyboard-first workflow on an unmodified 1280×800 live desktop.

Fresh diskless guest only. No host disk, user credentials or network.
Use --session for a manual-login test image. Captures are optional.
"""
import argparse
from pathlib import Path
import re
import runpy
import shutil
import tempfile
import time

from job_control import interrupt
from qemu_guest import qemu


Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]


def exercise(vm, args):
    ui = Desktop(vm, args.captures)

    def shot(name):
        time.sleep(.45)
        return ui.screen(name)

    def launch(name, tag):
        vm.keys("alt-spc", ":" + name, "ret")
        vm.expect(f"[{tag}] connected", 12)
        time.sleep(.55)

    def menu():
        # Alt+/ enters the top bar. Move to the focused app's first menu.
        vm.keys("alt-slash", "right")

    if args.session:
        ui.sign_in()
    else:
        vm.expect("[BASTION] autologin OK", 60)
    vm.expect("[DOCK] ready", 20)
    time.sleep(.8)
    vm.keys("esc")
    launch("files", "FILES")
    before = shot("files")
    ui.check_close(before, 961, 113)
    vm.keys("alt-g", "right", "down")
    moved = shot("move-preview")
    if before[50*3840:700*3840] == moved[50*3840:700*3840]:
        raise RuntimeError("Missing keyboard move preview")
    vm.keys("esc")
    if before[50*3840:700*3840] != shot("cancelled")[50*3840:700*3840]:
        raise RuntimeError("Cancel changed Files or its position")
    vm.keys("alt-g", "right", "down", "ret")
    ui.check_close(shot("moved"), 977, 129)
    vm.keys("alt-r", "right", "spc", "right", "ret")
    ui.check_close(shot("resized"), 994, 129)
    vm.keys("alt-r", "left", "spc", "left", "ret")
    ui.check_close(shot("original-size"), 977, 129)
    vm.keys("alt-0")
    ui.check_close(shot("centered"), 961, 113)
    print("Window: PASS (keyboard preview, cancellation, move, coarse/fine sizing and center)")
    menu()
    popup = shot("files-menu")
    if popup[40*3840:250*3840] == before[40*3840:250*3840]:
        raise RuntimeError("Keyboard menu did not open")
    vm.keys("ret")
    time.sleep(.4)
    vm.keys(":studio", "ret")
    vm.expect("[FILES] op=mkdir path=/home/live/studio", 8)
    vm.keys("alt-slash", "left")
    shot("quick-controls")
    vm.keys("esc")
    time.sleep(.4)
    # Esc cancels a panel, not its underlying app. Navigation or dismissal
    # must not change which folder is selected in Files.
    vm.keys("ret", "ctrl-e", ":shore", "dot", ":txt", "ret")
    vm.expect("[FILES] op=create path=/home/live/studio/shore.txt", 8)
    vm.expect("[EDIT] connected", 12)
    time.sleep(.6)
    # Ordinary typing dismisses the top bar and reaches the original
    # client. The same row as in Files must now mean Editor → Save.
    vm.keys("alt-slash", ":harbor", "ret")
    menu()
    shot("editor-menu")
    vm.keys("ret")
    vm.expect("[EDIT] saved /home/live/studio/shore.txt (2 lines)", 8)
    time.sleep(.4)
    print("Menus: PASS (keyboard open, cancel, typing and per-window commands)")

    vm.keys(":first", "ret", "ctrl-n", ":second", "ret")
    shot("documents")
    vm.keys("ctrl-w")
    vm.expect("[EDIT] unsaved changes", 6)
    vm.keys("ret")  # safe default: keep editing the active tab
    vm.expect("[EDIT] cancelled", 6)
    vm.keys("alt-p", "ctrl-n", ":proof", "ret")
    vm.expect("[FILES] op=mkdir path=/home/live/studio/proof", 8)
    vm.keys("alt-n", "ctrl-t", "ctrl-z", "ctrl-y", "ctrl-s")
    vm.expect("[EDIT] saved /home/live/studio/shore.txt (3 lines)", 8)
    # A clean foreground document must not hide a dirty background one.
    vm.keys("ctrl-alt-q")
    vm.expect("[LUMEN] review unsaved document", 8)
    vm.expect("[EDIT] unsaved changes", 8)
    shot("review")
    vm.keys("ret")
    vm.expect("[EDIT] cancelled", 6)
    vm.keys("ctrl-g", "ctrl-u")
    vm.line("/home/live/studio/tide.txt")
    vm.expect("[EDIT] saved /home/live/studio/tide.txt (2 lines)", 8)
    shot("saved-tabs")
    vm.keys("esc")
    vm.expect("[EDIT] exit", 8)
    time.sleep(.5)
    vm.keys("ctrl-t")
    vm.expect("[TERM] cwd=/home/live/studio", 8)
    vm.expect("[TERM] connected", 8)
    time.sleep(.7)
    vm.line("echo harbor > check")
    vm.line("echo first >> check")
    vm.line("echo second > other")
    interrupt(vm, "both documents", "diff check shore.txt && diff other tide.txt && sleep 30")
    print("Editor: PASS (independent edits, background review, cancellation and saved bytes)")
    interrupt(vm, "preview input", "cp /usr/share/dawn.png lake.png && sleep 30")
    vm.line("exit")
    vm.expect("[TERM] exit", 10)
    time.sleep(.5)
    if vm.log.read_bytes().count(b"[EDIT] connected") != 1:
        raise RuntimeError("The two documents did not share a single Editor window")

    def select(name):
        vm.keys("ctrl-f", "ctrl-u", ":" + name, "tab")

    select("lake")
    vm.keys("2")
    shot("thumbnail")
    vm.keys("spc")
    vm.expect("[FILES] preview-ready=image", 8)
    preview = shot("image")
    # The selected 1280×800 print has a bright sky and dark foreground.
    # An icon, a loading tile or an empty well isn't a decoded preview.
    colors = set()
    for y in range(350, 450, 2):
        for x in range(762, 882, 2):
            i = (1280*y+x)*3
            colors.add(preview[i:i+3])
    if len(colors) < 400:
        raise RuntimeError(f"Image inspector contains only {len(colors)} colors")
    select("shore")
    vm.expect("[FILES] preview-ready=text", 8)
    shot("text")
    vm.keys("esc", "esc", "s")
    vm.expect("[FILES] sort=Size order=desc tab=1", 6)
    vm.keys("r")
    vm.expect("[FILES] sort=Size order=asc tab=1", 6)
    shot("sort")
    print("Files: PASS (image pixels, text preview, sort and reverse)")

    select("tide")
    vm.keys("ctrl-d")
    shot("move-to-trash")
    vm.keys("tab", "ret")
    path = "/home/live/studio/tide.txt"
    vm.expect("[FILES] op=trash path=" + path, 8)
    vm.keys("alt-w")
    vm.expect("[FILES] exit", 6)
    time.sleep(.5)
    launch("files", "FILES")
    vm.keys("y")
    vm.expect("[FILES] trash count=1 partial=0", 8)
    shot("trash")
    vm.keys("ret", "tab", "ret")
    vm.expect("[FILES] op=restore path=" + path, 8)
    vm.keys("ctrl-t")
    vm.expect("[TERM] connected", 8)
    time.sleep(.7)
    interrupt(vm, "restored exact bytes", "diff studio/other studio/tide.txt && sleep 30")
    print("Trash: PASS (close Files, reopen, restore by original path and verify content)")
    if args.transfers:
        transfers(ui)


def transfers(ui):
    """Opt-in: create a conflict and interrupt real work, never a timed mock."""
    vm = ui.vm
    vm.line("exit")
    vm.expect("[TERM] exit", 8)
    time.sleep(.5)
    vm.keys("ctrl-f", ":studio", "ret", "ctrl-f", ":tide", "tab", "ctrl-d", "tab", "ret")
    path = "/home/live/studio/tide.txt"
    vm.expect("[FILES] op=trash path=" + path, 8)
    vm.keys("ctrl-t")
    vm.expect("[TERM] cwd=/home/live/studio", 8)
    vm.expect("[TERM] connected", 8)
    time.sleep(.7)
    interrupt(vm, "occupy old name", "cp check tide.txt && sleep 30")
    vm.line("exit")
    vm.expect("[TERM] exit", 8)
    time.sleep(.5)
    vm.keys("y", "ret", "tab", "ret")
    vm.expect("[FILES] conflict path=" + path, 8)
    time.sleep(.3)
    ui.screen("restore-conflict")
    vm.keys("tab", "ret", "ctrl-u", ":recovered", "ret")
    vm.expect("[FILES] op=restore path=/home/live/studio/recovered", 8)
    vm.keys("ctrl-t")
    vm.expect("[TERM] connected", 8)
    time.sleep(.7)
    interrupt(vm, "both versions", "diff check tide.txt && diff other recovered && sleep 30")
    print("Conflict: PASS (Restore as kept both versions byte for byte)")

    # Tiny files make the loop long enough to see progress without filling
    # the live disk. Waiting for the PTY witness, not the echo, is essential.
    vm.line("mkdir bulk")
    vm.line("i=1")
    keys = {" ": "spc", ";": "semicolon", ">": "shift-dot", "/": "slash",
            "$": "shift-4", "(": "shift-9", ")": "shift-0", "=": "equal",
            "+": "shift-equal", "-": "minus"}
    script = "while test $i -lt 501; do echo $i > bulk/$i; i=$((i+1)); done"
    vm.keys(*(keys.get(c, c) for c in script), "ret")
    # The 500 child waits can take seconds on a software-emulated guest.
    time.sleep(22)
    interrupt(vm, "prepare copy", "test -f bulk/500 && sleep 30")
    vm.line("exit")
    vm.expect("[TERM] exit", 8)
    time.sleep(.5)
    vm.keys("ctrl-f", "ctrl-u", ":bulk", "tab", "ctrl-c", "ctrl-v", "ctrl-u", ":partial")
    start = vm.log.stat().st_size
    vm.command("sendkey ret 10")
    # Guest.expect's normal 150 ms poll can outlast the whole operation.
    deadline = time.monotonic()+8
    while b"[FILES] progress op=copy" not in vm.log.read_bytes()[start:]:
        if time.monotonic() > deadline:
            raise RuntimeError("No in-flight copy observed; cancellation not tested")
        time.sleep(.001)
    vm.command("sendkey esc 20")
    vm.offset = start
    vm.expect("[FILES] cancelled op=copy", 8)
    result = re.search(rb"cancelled op=copy items=(\d+)", vm.log.read_bytes()[start:])
    if not result or not 0 < int(result[1]) < 501:
        raise RuntimeError("No partially completed transfer observed")
    time.sleep(.35)
    ui.screen("cancelled-copy")
    vm.keys("ctrl-t")
    vm.expect("[TERM] connected", 8)
    time.sleep(.7)
    interrupt(vm, "original preserved", "test $(cat bulk/500) = 500 && sleep 30")
    print(f"Cancel: PASS (stopped after {int(result[1])} items, source readable)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--session", action="store_true")
    parser.add_argument("--transfers", action="store_true",
                        help="also test Restore as and cancellation during a 500-file copy")
    parser.add_argument("--captures", type=Path)
    args = parser.parse_args()
    if not args.iso.is_file():
        parser.error("expected a live desktop ISO")
    if args.captures:
        args.captures.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory() as tmp, qemu(
            Path(tmp), "workspace", ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
        try:
            exercise(vm, args)
        finally:
            if args.captures:
                shutil.copyfile(vm.log, args.captures / "workspace.log")
