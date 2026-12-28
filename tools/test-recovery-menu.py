#!/usr/bin/env python3
"""Boot the actual installed UEFI menu and repair the tenth root on a disposable disk."""
import argparse
import hashlib
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time
import uuid
import zlib

from qemu_guest import qemu


MIB = 1 << 20
ESP = uuid.UUID("c12a7328-f81f-11d2-ba4b-00a0c93ec93b")
ROOT = uuid.UUID("a3618f24-0c76-4b3d-0001-000000000000")


def fixture(directory, iso):
    module = directory / "esp.img"
    subprocess.run(["xorriso", "-osirrox", "on", "-indev", iso, "-extract",
                    "/boot/esp.img", module], check=True)
    packed = module.read_bytes()
    data = zlib.decompress(packed[512:])
    if packed[:8] != b"LORINST3" or hashlib.sha256(packed[:52]+data).digest() != packed[52:84]:
        raise ValueError("Expected an intact LORINST3 installer module")
    clean = data[8*MIB:]
    state = 1024 + 58  # ext2 superblock s_state
    if clean[state:state+2] != b"\x01\x00" or len(clean) != 4096*struct.unpack_from("<I", packed, 8)[0]:
        raise ValueError("Expected a clean factory filesystem")

    # Keep the signed-off EFI files and both kernel slots unmodified.
    # Put nine placeholder roots before the real filesystem. The first
    # chooser entry cannot give a false positive for a selection of 10.
    end = 19 + (len(clean)+MIB-1)//MIB
    disk = bytearray((end+1)*MIB)
    last = len(disk)//512-1
    disk[450] = 0xee
    struct.pack_into("<II", disk, 454, 1, last)
    disk[510:512] = b"\x55\xaa"
    entries = bytearray(16384)
    parts = [(ESP, 1, 9)] + [(ROOT, i, i+1) for i in range(9,18)] + [(ROOT, 18, end)]
    for i, (kind, first, stop) in enumerate(parts):
        struct.pack_into("<16s16sQQ", entries, 128*i, kind.bytes_le, uuid.uuid4().bytes_le,
                         2048*first, 2048*stop-1)
    guid = uuid.uuid4().bytes_le
    for own, other, table in ((1, last, 2), (last, 1, last-32)):
        header = bytearray(struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 65536, 92, 0, 0,
                                       own, other, 34, last-33, guid, table, 128, 128,
                                       zlib.crc32(entries)))
        struct.pack_into("<I", header, 16, zlib.crc32(header))
        disk[512*own:512*own+92] = header
        disk[512*table:512*table+len(entries)] = entries
    disk[MIB:9*MIB] = data[:8*MIB]
    start = 18*MIB
    disk[start:start+len(clean)] = clean
    disk[start+state] = 0  # clear the clean flag in the disposable copy
    (directory / "disk.raw").write_bytes(disk)
    disk[start+state] = 1
    return disk, start, len(clean)


def run(directory, args):
    expected, start, size = fixture(directory, args.iso)
    shutil.copyfile(args.vars, directory / "vars.fd")
    opts = ["-drive", "if=none,id=target,file=disk.raw,format=raw",
            "-device", "virtio-blk-pci,drive=target",
            "-drive", f"if=pflash,unit=0,format=raw,readonly=on,file={args.code.resolve()}",
            "-drive", "if=pflash,unit=1,format=raw,file=vars.fd"]
    with qemu(directory, "recovery", opts) as vm:
        def capture(name):
            if args.captures:
                time.sleep(.25)
                vm.command("screendump frame.ppm")
                shutil.copyfile(directory / "frame.ppm", args.captures / (name + ".ppm"))
        try:
            # Keep the short installed boot menu open through firmware startup.
            for _ in range(82):
                vm.keys("home")
            vm.keys(*(["down"]*5))
            capture("menu")
            vm.keys("ret")
            vm.expect("LoricaOS Offline Recovery", 20)
            vm.expect("10. vblk0p10", 10)
            vm.expect("Select a partition", 4)
            vm.keys(":1x", "ret")
            vm.expect("Enter a number from the list.", 5)
            vm.expect("Select a partition", 5)
            capture("invalid")
            vm.keys(":10", "ret")
            vm.expect("Selected partition: vblk0p10", 10)
            vm.expect("Repair now?", 45)
            capture("confirm")
            vm.keys("y", "ret")
            vm.expect("Repair complete:", 45)
            capture("complete")
        finally:
            if args.captures:
                shutil.copyfile(vm.log, args.captures / "serial.log")
    actual = (directory / "disk.raw").read_bytes()
    if actual != expected:
        raise RuntimeError("Repaired disk differs from the clean fixture")
    repaired = directory / "repaired.ext2"
    repaired.write_bytes(actual[start:start+size])
    subprocess.run(["e2fsck", "-fn", repaired], check=True)
    print("PASS UEFI recovery, rejected malformed number, selected 10, exact repair and e2fsck")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--code", type=Path, default="/usr/share/OVMF/OVMF_CODE_4M.fd")
    parser.add_argument("--vars", type=Path, default="/usr/share/OVMF/OVMF_VARS_4M.fd")
    parser.add_argument("--captures", type=Path)
    args = parser.parse_args()
    if not all(path.is_file() for path in (args.iso, args.code, args.vars)):
        parser.error("Expected a desktop ISO and regular UEFI firmware files")
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory() as tmp:
        run(Path(tmp), args)
