#!/usr/bin/env python3
"""Boot the live desktop with a disposable NVMe drive and a blank USB stick.

Exercise SMART, GPT and FAT32. Never accept a user-supplied target device.
"""
import argparse
import hashlib
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time
import zlib

from qemu_guest import qemu

MIB = 1 << 20


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").digest()


def partition(path, empty=False):
    """Read and independently validate both on-disk maps while QEMU is paused."""
    last = path.stat().st_size // 512 - 1
    with path.open("rb") as f:
        mbr = f.read(512)
        assert mbr[450] == 0xee and mbr[510:] == b"\x55\xaa"
        entries = None
        for own, other, table in ((1, last, 2), (last, 1, last - 32)):
            f.seek(own * 512)
            hdr = bytearray(f.read(92))
            assert hdr[:8] == b"EFI PART"
            crc, = struct.unpack_from("<I", hdr, 16)
            hdr[16:20] = bytes(4)
            assert zlib.crc32(hdr) == crc
            assert struct.unpack_from("<QQ", hdr, 24) == (own, other)
            assert struct.unpack_from("<QII", hdr, 72) == (table, 128, 128)
            f.seek(table * 512)
            data = f.read(16384)
            assert zlib.crc32(data) == struct.unpack_from("<I", hdr, 88)[0]
            assert entries is None or entries == data
            entries = data
        if empty:
            assert not any(entries)
            return
        assert not any(entries[128:])
        assert entries[:16] == bytes.fromhex("a2a0d0ebe5b9334487c068b6b72699c7")
        start, end = struct.unpack_from("<QQ", entries, 32)
        assert start == 2048 and start < end <= last - 33
        f.seek(start * 512)
        return f.read((end - start + 1) * 512)


def workflow(vm, root, captures):
    def shot(name):
        if captures:
            time.sleep(.4)
            vm.command("screendump capture.ppm")
            shutil.copyfile(root / "capture.ppm", captures / (name + ".ppm"))

    def confirmed(key, action, name):
        vm.keys("t", key, ":" + name)
        shot("confirm-" + key)
        vm.keys("tab", "tab", "ret")
        vm.expect(f"[DISKS] layout={action} device={name} result=0", 30)
        vm.expect("[DISKS] devices=", 10)
        time.sleep(.3)

    usb = root / "usb.raw"
    blank = digest(usb)
    vm.expect("[DOCK] ready")
    vm.keys("esc", "alt-spc", ":files", "ret")
    vm.expect("[FILES] connected", 12)
    time.sleep(.5)
    vm.keys("g")
    vm.expect("[DISKS] ready=0", 10)
    vm.keys(":administrator", "ret")
    vm.expect("[DISKS] ready=1", 15)
    time.sleep(.4)
    vm.keys("h")
    vm.expect("[DISKS] health=1 device=nvme0", 6)
    shot("smart")
    vm.keys("down", "h")
    vm.expect("[DISKS] health=0 device=usb0", 6)
    vm.keys("t")
    shot("blank")
    # A mismatching device name cannot enable Confirm. Cancel, then
    # re-open and cancel again with the right name via the default button.
    vm.keys("n", ":usb1", "ret", "esc", "n", ":usb0", "tab", "ret")
    assert digest(usb) == blank
    confirmed("n", 16, "usb0")
    vm.command("stop")
    assert not any(partition(usb))
    vm.command("cont")
    vm.keys("down")
    confirmed("f", 17, "usb0d1")
    vm.command("stop")
    (root / "formatted").write_bytes(partition(usb))
    vm.command("cont")
    # Re-reading the table gives every partition a new generation. Explicitly
    # re-select after format rather than trusting the old partition by name.
    vm.keys("up", "up", "down", "down", "t", "c")
    vm.expect("[DISKS] check=probe device=usb0d1 result=1 error=0", 15)
    shot("formatted")
    vm.keys("o", "w", "tab", "ret")
    vm.expect("[DISKS] action=6 device=usb0d1 result=0", 15)
    shot("mounted")
    vm.keys("u")
    vm.expect("[DISKS] action=7 device=usb0d1 result=0", 15)
    confirmed("d", 18, "usb0d1")
    shot("deleted")
    # Leave the correctly typed confirmation open while replacing this
    # drive with another blank one of the same size on the same port.
    # A name-only check would create a perfectly valid GPT on the wrong disk.
    vm.keys("t", "n", ":usb0")
    vm.command("stop")
    vm.command("device_del first")
    vm.command("device_add usb-storage,drive=other,bus=xhci.0,port=1,id=second")
    vm.command("cont")
    vm.expect("[XHCI] usb-storage usb0 ", 12)
    vm.keys("tab", "tab", "ret")
    vm.expect("[DISKS] layout=16 device=usb0 result=-1", 10)
    shot("replaced")
    assert digest(root / "other.raw") == blank
    assert b"PANIC" not in vm.log.read_bytes()


def main():
    if not __debug__:
        raise SystemExit("Run without -O: disk assertions are required")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path)
    args = parser.parse_args()
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="disk-utility-") as tmp:
        root = Path(tmp)
        for name in ("keep.raw", "usb.raw", "other.raw"):
            with (root / name).open("xb") as f:
                f.truncate(96 * MIB)
        keep = digest(root / "keep.raw")
        options = ["-cdrom", str(args.iso.resolve()), "-boot", "order=d",
                   "-drive", "if=none,id=keep,format=raw,file=keep.raw",
                   "-device", "nvme,serial=KEEP,drive=keep",
                   "-drive", "if=none,id=stick,format=raw,file=usb.raw",
                   "-drive", "if=none,id=other,format=raw,file=other.raw",
                   "-device", "qemu-xhci,id=xhci",
                   "-device", "usb-storage,drive=stick,bus=xhci.0,port=1,id=first"]
        with qemu(root, "utility", options) as vm:
            try:
                workflow(vm, root, args.captures)
            except Exception:
                if args.captures:
                    vm.command("screendump failure.ppm")
                    shutil.copyfile(root / "failure.ppm", args.captures / "failure.ppm")
                raise
            finally:
                if args.captures:
                    shutil.copyfile(vm.log, args.captures / "serial.log")
        assert digest(root / "keep.raw") == digest(root / "other.raw") == keep
        partition(root / "usb.raw", empty=True)
        subprocess.run([shutil.which("fsck.fat") or "fsck_msdos", "-n", root / "formatted"],
                       check=True, timeout=60)
        subprocess.run(["mdir", "-i", root / "formatted", "::"], check=True, timeout=30)
        print("Disk Utility: SMART, cancellation, USB create, FAT32, mount, delete, "
              "stale confirmation refused, replacement and NVMe unchanged PASS")


if __name__ == "__main__":
    main()
