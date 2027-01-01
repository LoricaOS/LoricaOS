#!/usr/bin/env python3
"""Build the installed FAT16 ESP and, for unsigned x86 media, BIOS stages."""

import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

import packed_disk


TOOLS = Path(__file__).resolve().parent
SECTOR = 512
SLOT = 3 << 20
ESP = 8 << 20
BIOS_LBA = 64
STAGE_SECTORS = 128


def bios_stages(limine):
    """Have Limine install its own stages on a disposable GPT fixture.

    The real disk has the same BIOS Boot partition at LBAs 64..2047.
    Retain only the executable prefix of the MBR and the second stage.
    Setup generates the partition table and unique IDs on the target.
    """
    with tempfile.TemporaryDirectory() as tmp:
        image = Path(tmp) / "bios.raw"
        with image.open("xb") as f:
            f.truncate(8 << 20)
        subprocess.run(["sgdisk", "--clear", "--set-alignment=1",
                        f"--new=1:{BIOS_LBA}:2047", "--typecode=1:ef02", image],
                       check=True, stdout=subprocess.DEVNULL)
        subprocess.run([limine, "bios-install", "--quiet", image], check=True)
        with image.open("rb") as f:
            mbr = f.read(SECTOR)
            if (mbr[510:] != b"\x55\xaa" or not any(mbr[:440]) or
                    struct.unpack_from("<Q", mbr, 0x1a4)[0] != BIOS_LBA * SECTOR):
                raise ValueError("unexpected Limine BIOS install layout")
            f.seek(BIOS_LBA * SECTOR)
            stage = f.read(STAGE_SECTORS * SECTOR)
            if not any(stage) or any(f.read((2048 - BIOS_LBA - STAGE_SECTORS) * SECTOR)):
                raise ValueError("missing or oversized BIOS second stage")
    # Store in FAT16 reserved sectors 1..129. The complete ESP is covered
    # by the factory digest and by Limine's live module hash.
    tag = struct.pack("<8sII", b"LORBIOS1", BIOS_LBA, STAGE_SECTORS)
    return (mbr[:440] + tag).ljust(SECTOR, b"\0") + stage


def build(output, mode, kernel, recovery, loaders):
    signed = bool(os.getenv("SECURE_BOOT_KEY") or os.getenv("SECURE_BOOT_CERT"))
    data = kernel.read_bytes()
    if not 0 < len(data) <= SLOT:
        raise ValueError("missing kernel or kernel exceeds 3 MiB ESP slot")
    bios = not signed and packed_disk.FEATURE in data
    slot = data.ljust(SLOT, b"\0")
    root = recovery.read_bytes()
    if bios:
        # Recover the space for the extra loader without changing the
        # geometry, kernel slots or any byte of the mounted recovery disk.
        packed = packed_disk.pack(root)
        if packed_disk.unpack(packed) != root:
            raise ValueError("recovery disk round trip failed")
        root = packed
    digest = hashlib.blake2b(slot).hexdigest()
    config = subprocess.check_output(
        ["sh", TOOLS / "gen-limine-conf.sh", mode],
        env=dict(os.environ, KERNEL_HASH=digest, OLD_KERNEL_HASH=digest,
                 RECOVERY_HASH=hashlib.blake2b(root).hexdigest()))
    conf = output.with_name(output.name + ".conf")
    conf.write_bytes(config)

    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        directory = Path(tmp)
        image = directory / "esp.img"
        with image.open("xb") as f:
            f.truncate(ESP)
        reserved = ["-R", str(2 + STAGE_SECTORS)] if bios else []
        subprocess.run(["mkfs.fat", "--invariant", "-i", "4c4f5249", "-F", "16", "-s", "1", *reserved, image],
                       check=True, stdout=subprocess.DEVNULL)
        if bios:
            stages = bios_stages(loaders / "limine")
            with image.open("r+b") as f:
                f.seek(14)
                if struct.unpack("<H", f.read(2))[0] < 2 + STAGE_SECTORS:
                    raise ValueError("insufficient FAT16 reserved sectors")
                f.seek(SECTOR)
                f.write(stages)
        for path in ("EFI", "EFI/BOOT", "boot"):
            subprocess.run(["mmd", "-i", image, "::" + path], check=True)

        def add(src, dst):
            subprocess.run(["mcopy", "-i", image, src, "::" + dst], check=True)

        for name, source in (("BOOTX64.EFI", loaders), ("BOOTIA32.EFI", TOOLS / "limine")):
            loader = directory / name
            subprocess.run([TOOLS / "prepare-limine-efi.sh", source / name, conf, loader],
                           check=True)
            add(loader, "EFI/BOOT/" + name)
        if bios:
            stage = directory / "limine-bios.sys"
            stage.write_bytes((loaders / stage.name).read_bytes())
            subprocess.run([loaders / "limine", "enroll-config", "--quiet", stage,
                            hashlib.blake2b(config).hexdigest()], check=True)
            add(stage, "boot/" + stage.name)
        (directory / "slot").write_bytes(slot)
        add(directory / "slot", "boot/aegis.elf")
        add(directory / "slot", "boot/aegis.old")
        (directory / "recovery").write_bytes(root)
        add(directory / "recovery", "boot/recovery.img")
        add(conf, "limine.conf")
        image.replace(output)


if __name__ == "__main__":
    build(Path(sys.argv[1]), sys.argv[2], *map(Path, sys.argv[3:]))
