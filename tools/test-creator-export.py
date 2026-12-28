#!/usr/bin/env python3
"""Create and edit a native app, export its sources as ZIP to a temporary USB volume,
eject from Files, then check both the filesystem and exact archive contents.
Needs QEMU, xorriso, mtools, e2fsprogs and fsck.fat (or macOS fsck_msdos).
"""

import argparse
from pathlib import Path
import runpy
import secrets
import shutil
import subprocess
import tempfile
import time
import zipfile

from qemu_guest import qemu

here = Path(__file__).resolve().parent
layout = runpy.run_path(str(here/"test-volumes.py"))["layout"]
Desktop = runpy.run_path(str(here/"test-desktop.py"))["Desktop"]
MIB = 1 << 20


def exercise(vm, ui, marker):
    def shot(name):
        time.sleep(.55)
        ui.screen(name)

    def authorize(request, device):
        vm.expect("[DISKS] ready=0", 12)
        time.sleep(.35)
        vm.keys(":administrator", "ret")
        vm.expect(f"[DISKS] USB request {request} selected {device}", 18)
        vm.expect("[DISKS] ready=1", 8)
        time.sleep(.4)

    vm.expect("[DOCK] ready", 65)
    time.sleep(1)
    vm.keys("esc", "alt-spc", ":editor", "ret")
    vm.expect("[EDIT] connected", 15)
    time.sleep(.6)
    vm.keys("ctrl-shift-n")
    vm.expect("[DEV] ready", 12)
    time.sleep(.45)
    vm.keys(":horizon", "ret")
    vm.expect("[DEV] created /home/live/Projects/horizon template=window", 12)
    vm.expect("file=/home/live/Projects/horizon/main.c", 12)
    shot("created")
    vm.keys("home", "slash", "slash", ":" + marker, "ret", "ctrl-s")
    vm.expect("[EDIT] saved /home/live/Projects/horizon/main.c", 8)
    vm.keys("alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 12)
    time.sleep(.7)
    vm.keys("u")
    shot("usb")
    vm.keys("ret")
    authorize("mount", "usb0d1")
    vm.keys("down", "w")
    shot("confirm-mount")
    vm.keys("tab", "ret")
    vm.expect("[DISKS] action=6 device=usb0d2 result=0", 12)
    shot("mounted")
    vm.keys("esc")
    time.sleep(.7)
    vm.keys("alt-spc", ":terminal", "ret")
    vm.expect("[TERM] connected", 12)
    time.sleep(.85)
    vm.keys(":cd", "spc", "shift-p", ":rojects", "ret")
    time.sleep(.3)
    vm.line("archive --quiet --create zip /mnt/usb0d2/horizon.zip horizon && exit")
    vm.expect("[TERM] exit", 18)
    time.sleep(.8)
    # Files has VOLUME access. Copy the saved source directly from the live
    # home so the independent check survives eject without reading the ZIP.
    vm.keys("ctrl-g", "shift-p", ":rojects", "slash", ":horizon", "ret")
    vm.expect("[FILES] go cwd=/home/live/Projects/horizon", 10)
    vm.keys("ctrl-f", ":main", "dot", "c", "tab", "ctrl-c")
    vm.keys("u", "ret")
    vm.expect("[FILES] volumes cwd=/mnt/usb0d2 count=1 mode=2", 10)
    vm.keys("ctrl-v")
    vm.expect("[FILES] volumes cwd=/mnt/usb0d2 count=2 mode=2", 10)
    vm.expect("[FILES] op=copy from=/home/live/Projects/horizon/main.c to=/mnt/usb0d2/main.c", 8)
    shot("exported")
    vm.keys("backspace")
    vm.expect("[FILES] volumes cwd=/mnt count=1", 8)
    vm.keys("u", "e")
    authorize("eject", "usb0")
    shot("confirm-eject")
    vm.keys("tab", "ret")
    vm.expect("[DISKS] action=8 device=usb0 result=0", 12)
    shot("ejected")
    vm.command("device_del stick")
    time.sleep(2.2)
    vm.keys("esc")
    time.sleep(.7)
    vm.keys("v")
    vm.expect("[FILES] volumes cwd=/mnt count=0", 10)
    if b"removed without eject" in vm.log.read_bytes():
        raise RuntimeError("Shell reported an unsafe removal after confirmed eject")
    print("New project, Files mount request, writable FAT32, Archive, safe eject and unplug PASS")


def template_bytes(root, iso):
    """Use the templates on the same ISO. A later checkout may have changed."""
    live = root/"live.img"
    subprocess.run(["xorriso", "-osirrox", "on", "-indev", iso, "-extract",
                    "/boot/rootfs.img", live], capture_output=True, check=True, timeout=30)
    expected = {}
    for leaf in ("main.c", "Makefile"):
        data = subprocess.run(["debugfs", "-R", "cat /usr/share/developer/window/"+leaf, live],
                              check=True, capture_output=True, timeout=15).stdout
        if not data:
            raise RuntimeError(f"Missing window template on ISO: {leaf}")
        expected["horizon/"+leaf] = data
    return expected


def verify(root, captures, expected):
    fat = root/"fat"
    with (root/"data.raw").open("rb") as source, fat.open("wb") as destination:
        source.seek(65*MIB)
        for _ in range(64):
            destination.write(source.read(MIB))
    subprocess.run([shutil.which("fsck.fat") or "fsck_msdos", "-n", fat], check=True, timeout=30)
    archive = root/"horizon.zip"
    saved = root/"main.c"
    subprocess.run(["mcopy", "-i", fat, "::/main.c", saved], check=True, timeout=20)
    if saved.read_bytes() != expected["horizon/main.c"]:
        raise RuntimeError("Saved main.c differs from the marker plus the ISO template")
    subprocess.run(["mcopy", "-i", fat, "::/horizon.zip", archive], check=True, timeout=20)
    with zipfile.ZipFile(archive) as z:
        entries = z.infolist()
        files = [i.filename for i in entries if not i.is_dir()]
        folders = [i.filename for i in entries if i.is_dir()]
        if sorted(files) != sorted(expected) or folders not in ([], ["horizon/"]) or z.testzip():
            raise RuntimeError(f"Unexpected ZIP contents: {z.namelist()!r}")
        for name, source in expected.items():
            if z.read(name) != source:
                raise RuntimeError(f"Source bytes changed on export: {name}")
            print(f"Verified {name} ({len(source)} bytes)")
    if captures:
        shutil.copyfile(archive, captures/archive.name)
    print("FAT32 consistency and independent byte-for-byte ZIP verification PASS")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path)
    args = parser.parse_args()
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="creator-export-") as tmp:
        root = Path(tmp)
        expected = template_bytes(root, args.iso.resolve())
        marker = "export" + secrets.token_hex(8)
        expected["horizon/main.c"] = b"//" + marker.encode() + b"\n" + expected["horizon/main.c"]
        layout(root, "ext2", "fat32", False)
        options = ["-cdrom", str(args.iso.resolve()), "-boot", "order=d",
                   "-drive", "if=none,id=data,format=raw,file=data.raw",
                   "-device", "qemu-xhci,id=xhci",
                   "-device", "usb-storage,drive=data,bus=xhci.0,id=stick"]
        with qemu(root, "export", options) as vm:
            ui = Desktop(vm, args.captures)
            try:
                exercise(vm, ui, marker)
            except Exception:
                if args.captures:
                    ui.screen("failed")
                raise
            finally:
                if args.captures:
                    shutil.copyfile(vm.log, args.captures/"export.log")
        verify(root, args.captures, expected)


if __name__ == "__main__":
    main()
