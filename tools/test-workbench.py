#!/usr/bin/env python3
"""Test the workbench on a fresh 1280x800 Stride live ISO.

Uses a diskless two-CPU guest with no network or host folders.
"""
import argparse
import contextlib
import json
import socket
from pathlib import Path
import re
import runpy
import shutil
import tempfile
import time

from qemu_guest import qemu

desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))
Desktop = desktop["Desktop"]


@contextlib.contextmanager
def keyboard(vm):
    """QMP lets us release Tab while keeping Alt held across screenshots."""
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(5)
        with contextlib.chdir(vm.log.parent):
            sock.connect("keys")
        with sock.makefile("rb") as stream:
            def command(name, **params):
                request = {"execute": name, "arguments": params}
                sock.sendall(json.dumps(request).encode() + b"\n")
                while True:
                    reply = json.loads(stream.readline())
                    if "return" in reply:
                        return
                    if "error" in reply:
                        raise RuntimeError(reply["error"])

            def send(*changes):
                events = [{"type": "key", "data": {"down": item[0] == "+",
                           "key": {"type": "qcode", "data": item[1:]}}} for item in changes]
                command("input-send-event", events=events)

            if "QMP" not in json.loads(stream.readline()):
                raise RuntimeError("Expected QMP keyboard control")
            command("qmp_capabilities")
            yield send


def windows(vm, out):
    """Check three real focus targets, including reverse order and release."""
    ui = Desktop(vm, out)
    time.sleep(.4)
    background = ui.screen("desktop")
    for app, tag in (("files", "FILES"), ("editor", "EDIT"), ("terminal", "TERM")):
        vm.keys("alt-spc", ":" + app, "ret")
        vm.expect(f"[{tag}] connected", 12)
        time.sleep(.55)

    original = ui.screen("windows-original")

    def body(image):
        # Avoid the blinking prompt and the initial pointer at (640, 400).
        # Guest cursor updates can arrive a frame after the underlying scene.
        return image[270*3840:390*3840] + image[432*3840:560*3840]

    vm.keys("alt-d")
    time.sleep(.65)
    if body(ui.screen("desktop-shown")) != body(background):
        raise RuntimeError("Show Desktop left a window visible")
    vm.keys("alt-d")
    time.sleep(.65)
    if body(ui.screen("desktop-restored")) != body(original):
        raise RuntimeError("Show Desktop did not restore the top window")
    # Terminal -> Editor, then reverse from Editor -> Files. If either
    # chord leaks into a client or launches Setup, the mkdir won't happen.
    with keyboard(vm) as send:
        send("+alt", "+tab", "-tab")
        time.sleep(.65)
        preview = ui.screen("windows-preview")
        send("+esc", "-esc", "-alt")
        time.sleep(.55)
        cancelled = ui.screen("windows-cancel")
        if body(original) != body(cancelled):
            raise RuntimeError("Escape while holding Alt changed focus")
        send("+alt", "+tab", "-tab", "-alt")
    time.sleep(.65)
    editor_frame = ui.screen("windows-editor")
    if len({body(image) for image in (original, preview, editor_frame)}) != 3:
        raise RuntimeError("Did not observe distinct held and released Alt+Tab frames")
    vm.keys("alt-shift-tab")
    time.sleep(.55)
    ui.screen("windows-reverse")
    vm.keys("ctrl-n", ":switched", "ret")
    vm.expect("[FILES] op=mkdir path=/home/live/switched", 8)
    vm.keys("alt-tab")
    time.sleep(.5)
    vm.keys("alt-w")
    vm.expect("[EDIT] exit", 8)
    time.sleep(.45)
    vm.keys("alt-w")
    vm.expect("[FILES] exit", 8)
    time.sleep(.45)
    vm.line("exit")
    vm.expect("[TERM] exit", 8)
    time.sleep(.5)
    # A Quick Terminal behind an app should disappear with the group.
    # Otherwise it takes Alt+D as PTY input and traps the hidden windows.
    vm.keys("ctrl-alt-t")
    time.sleep(.75)
    if body(ui.screen("quick-terminal")) == body(background):
        raise RuntimeError("Quick Terminal did not open")
    vm.keys("alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 12)
    time.sleep(.6)
    vm.keys("alt-d")
    time.sleep(.65)
    if body(ui.screen("quick-hidden")) != body(background):
        raise RuntimeError("Quick Terminal stayed visible behind Files")
    vm.keys("alt-d")
    time.sleep(.5)
    vm.keys("alt-w")
    vm.expect("[FILES] exit", 8)
    time.sleep(.55)
    if body(ui.screen("quick-restored")) == body(background):
        raise RuntimeError("Quick Terminal was lost after Show Desktop")
    vm.keys("ctrl-alt-t")
    time.sleep(.5)
    if body(ui.screen()) != body(background):
        raise RuntimeError("Could not dismiss Quick Terminal after restore")
    print("Lumen: PASS (Show Desktop, Quick Terminal, Alt+Tab preview, cancel, reverse and release)")


def topbar(vm, out):
    """Hit the first screen row and dispatch an actual Files command."""
    ui = Desktop(vm, out)
    vm.keys("alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 12)
    time.sleep(.55)
    vm.keys("alt-3")
    time.sleep(.65)
    ui.check_close(ui.screen("topbar-maximized"), 1280, 34)

    # The regular click helper tolerates two pixels of drift. Drive the
    # pointer past the top and verify its actual hotspot before pressing.
    ui.move(72, 14)
    vm.command("mouse_move 0 -80")
    time.sleep(.3)
    pos = desktop["pointer"](ui.screen("topbar-edge"))
    if not pos or pos[1] != 0 or abs(pos[0]-72) > 2:
        raise RuntimeError(f"Expected Files on row zero, got pointer at {pos}")
    vm.command("mouse_button 1")
    time.sleep(.12)
    vm.command("mouse_button 0")
    time.sleep(.35)
    ui.screen("topbar-menu")
    ui.click(95, 53)
    vm.keys(":topbar", "ret")
    vm.expect("[FILES] op=mkdir path=/home/live/topbar", 8)
    vm.keys("alt-w")
    vm.expect("[FILES] exit", 8)
    time.sleep(.5)
    print("Top bar: PASS (maximized window, Files at row zero, New Folder)")


def editor(vm, out):
    """Prove the jump, duplicate and history shortcuts against hand-typed text."""
    ui = Desktop(vm, out)

    def shot(name):
        time.sleep(.45)
        return ui.screen("editor-" + name)

    def document(name):
        # Normalize the caret and selection. Compare the first rows of the
        # maximized document, excluding the toolbar and transient status.
        vm.keys("ctrl-a")
        pixels = shot(name)
        return b"".join(pixels[y*3840:y*3840+320*3] for y in range(155, 340))

    vm.keys("alt-spc", ":editor", "ret")
    vm.expect("[EDIT] connected", 12)
    time.sleep(.55)
    vm.keys("alt-3", "ctrl-n", ":red", "ret", ":ble", "ret", ":green")
    # Inserting 'u' at 2:3 turns 'ble' into 'blue' only at the exact target.
    vm.keys("ctrl-shift-g", "2", "shift-semicolon", "3")
    shot("go-to")
    vm.keys("ret", "u", "ctrl-shift-k")
    shot("duplicate")
    duplicated = document("result")
    vm.keys("ctrl-z")
    undone = document("undo")
    vm.keys("ctrl-y")
    redone = document("redo")
    vm.keys("ctrl-shift-j")
    indented = document("indent")
    vm.keys("ctrl-shift-h")
    outdented = document("outdent")
    if indented == redone or outdented != redone:
        raise RuntimeError("Block indentation did not change and restore the selected lines")

    # Each comparison above leaves all text selected. Replace it by typing
    # the expected documents from scratch, without either new shortcut.
    vm.keys(":red", "ret", ":blue", "ret", ":green")
    single = document("expected-single")
    vm.keys(":red", "ret", ":blue", "ret", ":blue", "ret", ":green")
    double = document("expected-double")
    vm.keys("ctrl-q")
    vm.expect("[EDIT] unsaved changes", 8)
    vm.keys("tab", "ret")
    vm.expect("[EDIT] exit", 8)
    time.sleep(.45)

    if single == double:
        raise RuntimeError("Editor did not render distinct three- and four-line references")
    if duplicated != double:
        raise RuntimeError("Go to 2:3 and Duplicate did not produce two blue lines")
    if undone != single or redone != double:
        raise RuntimeError("Editor undo/redo did not remove and restore exactly one blue line")
    print("Editor: PASS (Go to Line and column, Duplicate, undo, redo, indentation and discard)")


def files(vm, out):
    """Navigate a fresh live desktop and prove the paths with real mkdir calls."""
    ui = Desktop(vm, out)

    def shot(name):
        time.sleep(.45)
        ui.screen("files-" + name)

    def mkdir(name, parent):
        vm.keys("ctrl-n", ":" + name, "ret")
        vm.expect(f"[FILES] op=mkdir path={parent}/{name}", 8)

    vm.keys("alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 12)
    time.sleep(.55)
    home = "/home/live"
    mkdir("waypoint", home)  # creation selects the new folder
    vm.keys("ctrl-p")
    vm.expect("[FILES] copied path", 8)

    # Text pasted in the listing must not start a duplicate-file dialog.
    # A modal dialog here would consume the following tab and Go commands.
    vm.keys("ctrl-v")
    time.sleep(.35)
    vm.keys("ctrl-b", "ctrl-shift-p", ":go")
    shot("commands")
    vm.keys("ret")
    vm.line("/usr")
    vm.expect("[FILES] go cwd=/usr", 8)
    vm.keys("ctrl-g", ":missingfolder", "ret")
    vm.expect("[FILES] operation failed errno=2", 8)
    shot("missing-folder")

    # Recover in the same field. The clipboard must hold the selected
    # folder's absolute path, since the active tab now starts in /usr.
    vm.keys("ctrl-u", "ctrl-v")
    shot("pasted-path")
    vm.keys("ret")
    vm.expect(f"[FILES] go cwd={home}/waypoint", 8)
    mkdir("proof", home + "/waypoint")
    shot("visited")
    vm.keys("ctrl-g")
    vm.line(".././waypoint/proof")
    vm.expect(f"[FILES] go cwd={home}/waypoint/proof", 8)
    vm.keys("ctrl-w", "ctrl-l")
    mkdir("homeproof", home)
    vm.keys("ctrl-shift-b")
    vm.expect("[FILES] reopened tab=2 cwd=/home/live/waypoint/proof", 8)
    mkdir("restored", home + "/waypoint/proof")
    shot("reopened")
    vm.keys("alt-w")
    vm.expect("[FILES] exit", 8)
    time.sleep(.45)
    print("Files: PASS (command palette, Copy Path, Go to Folder, retry, relative paths, reopen tab)")


def terminal(vm, out):
    """Find two off-screen hits, then finish a command started before Find."""
    ui = Desktop(vm, out)
    vm.offset = vm.log.stat().st_size
    vm.keys("alt-spc", ":term", "ret")
    vm.expect("[TERM] connected", 12)
    time.sleep(.65)
    size = re.match(rb" (\d+)x(\d+) cols=(\d+) rows=(\d+)", vm.log.read_bytes()[vm.offset:])
    if not size:
        raise RuntimeError("Missing Terminal grid dimensions")
    width, height, cols, rows = map(int, size.groups())
    # First window in the 1280×800 work area, 30px title and 1px border.
    left, top = (1280-width)//2, 34+31+(800-34-96-32-height)//2
    cw, ch = (width-32)//cols, (height-60)//rows
    marker = "wayfinder"

    def shot(name):
        time.sleep(.45)
        return ui.screen("term-" + name)

    def grid(pixels):
        # Ignore the blinking PTY cursor on the last line and the scroll bar.
        start = ((top+12)*1280+left+12)*3
        end = start + (rows-1)*ch*1280*3
        return b"".join(pixels[i:i+cols*cw*3] for i in range(start, end, 1280*3))

    vm.line("echo " + marker)
    vm.keys(*(["ret"] * (rows+2)), ":eit", "ctrl-a")
    live = shot("live")
    # Read the theme accent from the idle status dot. A hit paints two
    # complete rows in this exact color across all matched cells.
    dot = ((top+height-18)*1280+left+18)*3
    underline = live[dot:dot+3] * (cw*len(marker))

    def hit(pixels):
        matches = []
        stride = cols*cw*3
        for row in range(rows-1):
            base = ((row+1)*ch-2)*stride
            x = pixels[base:base+stride].find(underline)
            if x >= 0 and x % (cw*3) == 0 and pixels.startswith(underline, base+stride+x):
                matches.append((row, x//(cw*3)))
        if len(matches) != 1:
            raise RuntimeError(f"Expected one highlighted Terminal hit, got {matches}")
        return matches[0]

    vm.keys("ctrl-shift-f", ":" + marker)
    newest = grid(shot("output"))
    vm.keys("up")
    older = grid(shot("command"))
    row, col = hit(newest)
    prev_row, prev_col = hit(older)
    if col or prev_col < 5 or prev_row + 1 != row or newest == grid(live):
        raise RuntimeError("Expected echo output and preceding command in scrollback")
    vm.keys("ret")
    if grid(shot("next")) != newest:
        raise RuntimeError("Enter did not return to the output")
    vm.keys("down")
    if grid(shot("wrapped")) != older:
        raise RuntimeError("Down did not wrap to the command")
    vm.keys("z")
    if grid(shot("no-match")) != grid(live):
        raise RuntimeError("An unmatched query left old highlights or changed the view")
    vm.keys("backspace")
    if grid(shot("edited")) != newest:
        raise RuntimeError("Backspace did not recover the match")
    vm.keys("esc")
    if grid(shot("restored")) != grid(live):
        raise RuntimeError("Escape did not restore the original viewport")
    # Compare the same full grid, excluding the active cursor row.
    vm.keys("ctrl-shift-u")
    zoomed = grid(shot("zoom"))
    if zoomed == grid(live):
        raise RuntimeError("Zoom In did not change the rendered grid")
    vm.keys("ctrl-shift-o")
    if grid(shot("normal")) != grid(live):
        raise RuntimeError("Zoom Out failed to restore the grid")
    vm.keys("ctrl-shift-o", "ctrl-shift-p", ":reset")
    shot("commands")
    vm.keys("ret")
    if grid(shot("reset")) != grid(live):
        raise RuntimeError("Reset Zoom failed to restore the configured grid")
    # Ctrl+F must still advance stsh's cursor. Only then will "eit" become "exit".
    vm.keys("ctrl-f", "x", "ret")
    vm.expect("[TERM] exit", 8)
    time.sleep(.45)
    print("Terminal: PASS (scrollback highlights, navigation, wrap, edit, Escape, zoom, reset and PTY Ctrl+F)")


def screens(vm, out):
    """A shell command changes screens, prints, then hands the old rows back."""
    ui = Desktop(vm, out)
    vm.keys("alt-spc", ":terminal", "ret")
    vm.expect("[TERM] connected", 12)
    time.sleep(.65)

    def line(text):
        codes = {" ": "spc", "\\": "backslash", "[": "bracket_left",
                 "'": "apostrophe", "?": "shift-slash", "%": "shift-5",
                 ">": "shift-dot", "-": "minus"}
        vm.keys(*(codes.get(ch, ch) for ch in text), "ret")

    def banner(name):
        time.sleep(.55)
        # The top six rows contain the greeting on the regular screen.
        # This region stays above the prompt as commands are entered.
        pixels = ui.screen("shell-" + name)
        return pixels[80*3840:177*3840]

    vm.line("echo studio-42 > reference")
    line(r"printf '%s-%d\n' studio 42 > formatted")
    original = banner("primary")
    line(r"printf '\033[?1049h%s\n' alternate")
    alternate = banner("alternate")
    line(r"printf '\033[?1049l'")
    restored = banner("restored")
    if original == alternate or restored != original:
        raise RuntimeError("DEC 1049 did not change and restore the primary screen")
    # Only a successful comparison can run exit.
    vm.line("diff reference formatted && exit")
    vm.expect("[TERM] exit", 8)
    time.sleep(.5)
    print("stsh: PASS (printf formatting, redirection, alternate screen and primary restoration)")


def settings(vm, out):
    ui = Desktop(vm, out)
    vm.keys("alt-spc", ":settings", "ret")
    vm.expect("[SETTINGS] connected", 15)
    time.sleep(.6)
    vm.keys("ctrl-f", ":commands", "ret", "ret")
    vm.expect("[SETTINGS] confirmation", 6)
    time.sleep(.45)
    ui.screen("settings-shortcuts")
    vm.keys("esc", "esc")
    vm.expect("[SETTINGS] exit", 8)
    print("Settings: PASS (command search opens keyboard shortcuts)")


def installer(vm, out):
    """The live shortcut must stay distinct even on a windowless desktop."""
    vm.keys("alt-tab", "alt-shift-tab")
    time.sleep(.6)
    if b"[INSTALLER] screen=" in vm.log.read_bytes():
        raise RuntimeError("Window navigation accidentally started Setup")
    vm.keys("ctrl-alt-i")
    vm.expect("[INSTALLER] screen=1", 12)
    vm.expect("[LUMEN] installer ready", 12)
    time.sleep(.5)
    Desktop(vm, out).screen("setup-shortcut")
    print("Setup: PASS (Ctrl+Alt+I still opens the installer)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--session", action="store_true", help="sign in on a manual-login image")
    parser.add_argument("--captures", type=Path)
    parser.add_argument("--keyboard", choices=("ps2", "virtio", "usb"), default="ps2",
                        help="disable the PS/2 controller for virtio and USB coverage")
    checks = {fn.__name__: fn for fn in
              (windows, topbar, editor, files, terminal, screens, settings, installer)}
    parser.add_argument("--only", choices=checks)
    args = parser.parse_args()
    if args.keyboard != "ps2":
        if args.only == "topbar":
            parser.error("the top bar test needs the PS/2 pointer")
        del checks["topbar"]
    if not args.iso.is_file():
        parser.error("expected a live desktop ISO")
    out = args.captures
    if out:
        out.mkdir(exist_ok=True, parents=True)
    options = ["-cdrom", str(args.iso.resolve()), "-boot", "order=d",
               "-qmp", "unix:keys,server=on,wait=off"]
    if args.keyboard != "ps2":
        options += ["-machine", "i8042=off"]
        if args.keyboard == "virtio":
            options += ["-device", "virtio-keyboard-pci"]
        else:
            options += ["-device", "qemu-xhci,id=xhci", "-device", "usb-kbd,bus=xhci.0"]
    with tempfile.TemporaryDirectory() as tmp, qemu(Path(tmp), "workbench", options) as vm:
        try:
            if args.session:
                Desktop(vm, out).sign_in()
            else:
                vm.expect("[BASTION] autologin OK", 60)
            vm.expect("[DOCK] ready", 20)
            time.sleep(.85)
            vm.keys("esc")
            for name, check in checks.items():
                if not args.only or args.only == name:
                    check(vm, out)
        except Exception:
            if out:
                Desktop(vm, out).screen("failure")
            raise
        finally:
            if out:
                shutil.copyfile(vm.log, out / "workbench.log")
