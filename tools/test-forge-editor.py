#!/usr/bin/env python3
"""Exercise Editor programming shortcuts and saved documents in a diskless live VM."""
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

    def shot(name):
        time.sleep(.65)
        return ui.screen(name)

    def save_as(file):
        vm.keys("ctrl-g", "ctrl-u")
        vm.line(file)
        vm.expect(f"[EDIT] saved /home/live/{file} (1 lines)", 10)

    vm.expect("[BASTION] autologin OK", 60)
    vm.expect("[DOCK] ready", 20)
    time.sleep(.9)
    vm.keys("esc", "alt-spc", ":editor", "ret")
    vm.expect("[EDIT] connected", 12)
    time.sleep(.7)
    vm.keys("alt-3")
    save_as("hello.c")
    # Type only the opening brace. The closing brace, new line and
    # indentation must all come from the Editor.
    vm.keys(":int", "spc", ":main", "shift-9", "shift-0", "spc", "shift-bracket_left",
            "ret", ":return", "spc", ":17", "semicolon", "ctrl-s")
    vm.expect("[EDIT] saved /home/live/hello.c (3 lines)", 8)
    vm.keys("ctrl-n")
    save_as("demo.py")
    vm.keys(":def", "spc", ":double", "shift-9", "x", "shift-0", "shift-semicolon",
            "ret", ":return", "spc", "x", "spc", "shift-8", "spc", "2", "ctrl-s")
    vm.expect("[EDIT] saved /home/live/demo.py (2 lines)", 8)
    vm.keys("ctrl-shift-e")
    shot("explorer")
    vm.keys("ctrl-shift-f", ":17")
    shot("results")
    vm.keys("ret")
    vm.expect("[EDIT] folder match /home/live/hello.c line=2 column=12", 8)
    vm.keys(":23", "ctrl-s")
    vm.expect("[EDIT] saved /home/live/hello.c (3 lines)", 8)
    vm.keys("ctrl-shift-e", "tab", "ctrl-shift-s")
    shot("split")
    # Edit the right-hand document and verify the actual destination.
    ui.click(1010, 241)
    vm.keys("ctrl-shift-g", "2", "ret", "ctrl-e", "backspace", "3", "ctrl-s")
    vm.expect("[EDIT] saved /home/live/demo.py (2 lines)", 8)
    shot("edited")
    print("Editor folder jump, split editing and both save destinations passed")
    vm.keys("ctrl-q")
    vm.expect("[EDIT] exit", 8)
    time.sleep(.65)
    vm.keys("alt-spc", ":terminal", "ret")
    vm.expect("[TERM] connected", 10)
    time.sleep(.6)
    # Compare complete bytes in the live guest, including newlines, spaces
    # and paired delimiters. Only an exact match reaches the final exit.
    codes = {" ": "spc", "'": "apostrophe", "(": "shift-9", ")": "shift-0",
             "{": "shift-bracket_left", "}": "shift-bracket_right", ";": "semicolon",
             "\\": "backslash", ":": "shift-semicolon", "*": "shift-8", ">": "shift-dot"}
    for command in [r"printf 'int main() {\n    return 23;\n}' > c",
                    r"printf 'def double(x):\n    return x * 3' > py"]:
        vm.keys(*(codes.get(c, c) for c in command), "ret")
    vm.line("diff hello.c c && diff demo.py py && exit")
    vm.expect("[TERM] exit", 12)
    print("Editor paired braces, indentation, replacement and split edits verified byte for byte")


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
            Path(tmp), "editor", ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
        try:
            exercise(vm, args.captures)
        except Exception:
            if args.captures:
                Desktop(vm, args.captures).screen("failure")
            raise
        finally:
            if args.captures:
                shutil.copyfile(vm.log, args.captures / "editor.log")
