#!/usr/bin/env python3
"""Type, save and reopen a document twice on a disposable live desktop.

Run with python3 tools/test-desktop-workflow.py build/loricaos-desktop.iso.
The live user's home directory and all edits exist only in guest RAM. QMP
uses private pipes. No network, host disk, display server or image library.
"""

import argparse
import json
from pathlib import Path
import select
import subprocess
import tempfile
import time


def exercise(vm, work, evidence):
    log = work / "serial.log"

    def receive():
        while select.select([vm.stdout], [], [], 10)[0]:
            line = vm.stdout.readline()
            if not line:
                raise RuntimeError("QEMU exited")
            message = json.loads(line)
            if "error" in message:
                raise RuntimeError(message["error"])
            if "event" not in message:
                return message
        raise TimeoutError("QEMU monitor stopped responding")

    def qmp(command, **args):
        vm.stdin.write(json.dumps({"execute": command, "arguments": args}).encode() + b"\n")
        return receive()["return"]

    def keys(*codes):
        for code in codes:
            chord = [{"type": "qcode", "data": k} for k in code.split("-")]
            qmp("send-key", keys=chord, **{"hold-time": 40})
            time.sleep(0.09)  # Release each chord before sending the next.

    offset = 0

    def expect(marker, timeout=12):
        # Consume events in order. Reusing an earlier [EDIT] connected line
        # would hide a missed Enter after returning to the file manager.
        nonlocal offset
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            text = log.read_text(errors="replace")
            if vm.poll() is not None or "[PANIC]" in text:
                raise RuntimeError("guest stopped")
            i = text.find(marker, offset)
            if i >= 0:
                offset = i + len(marker)
                return
            time.sleep(0.1)
        raise TimeoutError(f"waiting for {marker!r}")

    def capture(name):
        if evidence:
            qmp("screendump", filename=str(evidence / (name + ".png")), format="png")

    def region(name, left, top, w, h):
        capture(name)
        path = work / "frame.ppm"
        qmp("screendump", filename=str(path))
        magic, size, depth, rgb = path.read_bytes().split(b"\n", 3)
        width, height = map(int, size.split())
        if magic != b"P6" or depth != b"255" or len(rgb) != width * height * 3:
            raise ValueError("unexpected QEMU framebuffer format")
        x, y = width // 2 + left, height // 2 + top
        starts = (3 * (row * width + x) for row in range(y, y + h))
        return b"".join(rgb[p:p + 3 * w] for p in starts)

    def document(name):
        # Compare only the two text lines in the centered 640x460 editor.
        time.sleep(0.6)  # The compositor animates newly presented windows.
        return region(name, -312, -176, 200, 42)

    def file_size(name):
        # The selected second row of Files displays the saved byte count.
        time.sleep(0.3)
        return region(name, 265, -141, 34, 20)

    def launch(app):
        keys("ctrl-alt-r")
        expect("[RUN] connected")
        keys(*app, "ret")
        expect("[RUN] launch " + app)

    def save(name):
        keys("ctrl-s")
        expect("[EDIT] saved /home/live/untitled.txt (2 lines)")
        frame = document(name)
        keys("esc")
        expect("[EDIT] exit")
        time.sleep(0.3)
        return frame

    def reopen(name, expected):
        keys("ret")
        expect("[FILES] open=/home/live/untitled.txt editor_pid=")
        expect("[EDIT] connected 640x460 file=/home/live/untitled.txt")
        if document(name) != expected:
            raise AssertionError("reopened text differs from saved text")

    if "QMP" not in receive():
        raise RuntimeError("missing QEMU greeting")
    qmp("qmp_capabilities")
    expect("[SHELL] ready", timeout=150)
    time.sleep(0.6)
    launch("editor")
    expect("[EDIT] connected 640x460 file=/home/live/untitled.txt")
    blank = document("blank")
    keys(*"hello", "spc", *"lorica", "ret", *"again", "up", *(["left"] * 5))
    saved = save("saved")
    if saved == blank:
        raise AssertionError("typing left the document blank")
    launch("filemanager")
    expect("[FILES] connected")
    time.sleep(0.6)
    keys("down")  # Pictures precedes the one file in the live home.
    original_size = file_size("selected")
    reopen("opened", saved)
    print("PASS: Run, Editor, two-line save and reopen from Files", flush=True)

    keys(*"new", "spc", *(["left"] * 4))
    edited = save("edited")
    if edited == saved:
        raise AssertionError("editing did not change the document")
    # No mouse click or app switch here. Closing Editor must return the
    # keyboard to Files, even though the dock and top bar are above it.
    if file_size("closed") == original_size:
        raise AssertionError("Files still shows the old size after a four-byte edit")
    reopen("reopened", edited)
    print("PASS: closing Editor returns keyboard focus to Files and preserves edits")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--evidence", type=Path, help="keep screenshots and serial output")
    args = parser.parse_args()
    if args.evidence:
        args.evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        log = work / "serial.log"
        with subprocess.Popen([
            "qemu-system-x86_64", "-machine", "pc", "-m", "2048M", "-nodefaults",
            "-cdrom", str(args.iso.resolve()), "-boot", "order=d", "-no-reboot",
            "-display", "none", "-vga", "std", "-nic", "none", "-qmp", "stdio",
            "-serial", "file:" + str(log), "-object", "rng-builtin,id=rng0",
            "-device", "virtio-rng-pci,rng=rng0",
        ], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as vm:
            try:
                exercise(vm, work, args.evidence)
            except Exception:
                if log.exists():
                    print(log.read_text(errors="replace")[-1200:])
                raise
            finally:
                if vm.poll() is None:
                    vm.kill()
                vm.wait()
                if args.evidence and log.exists():
                    (args.evidence / log.name).write_bytes(log.read_bytes())


if __name__ == "__main__":
    main()
