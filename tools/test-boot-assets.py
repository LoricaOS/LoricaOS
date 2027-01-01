#!/usr/bin/env python3
"""14.4B: inventory an unsigned development ESP, without writing the input.

Compare the complete current dual-copy layout with independent build inputs;
this is not an updater, an authorization decision or a Secure Boot check.
"""
import argparse
import hashlib
import os
from pathlib import Path
import runpy
import struct
import subprocess
import tarfile
import tempfile
from unittest import TestCase

from desktop_packages import elf_for
import packed_disk


TOOLS = Path(__file__).resolve().parent
SLOT = 3 << 20
SIZE = 8 << 20
LOADERS = ("BOOTX64.EFI", "BOOTIA32.EFI")
SIGNATURE = b"++CONFIG_B2SUM_SIGNATURE++"


def expected(profile, kernel, recovery, loaders):
    if not elf_for(kernel, "x86_64") or len(kernel) > SLOT:
        raise ValueError("missing, oversized or incompatible kernel")
    if not recovery or len(recovery) > SIZE - 2*SLOT:
        raise ValueError("missing or oversized recovery")
    bios = packed_disk.FEATURE in kernel
    if bios:
        recovery = packed_disk.pack(recovery)
    slot = kernel.ljust(SLOT, b"\0")
    digest = hashlib.blake2b(slot).hexdigest()
    mode = {"server": "server-installed", "desktop": "installed"}[profile]
    config = subprocess.check_output(
        ["sh", TOOLS / "gen-limine-conf.sh", mode],
        env=dict(os.environ, KERNEL_HASH=digest, OLD_KERNEL_HASH=digest,
                 RECOVERY_HASH=hashlib.blake2b(recovery).hexdigest()))
    files = {"boot/aegis.elf": slot, "boot/aegis.old": slot,
             "boot/recovery.img": recovery, "limine.conf": config}
    for name in LOADERS + (("limine-bios.sys",) if bios else ()):
        loader = loaders.get(name, b"")
        blank = SIGNATURE + b"0"*128
        if loader.count(SIGNATURE) != 1 or blank not in loader:
            raise ValueError(f"missing or already enrolled loader: {name}")
        path = ("boot/" if name == "limine-bios.sys" else "EFI/BOOT/") + name
        files[path] = loader.replace(blank, SIGNATURE + hashlib.blake2b(config).hexdigest().encode())
    if sum(map(len, files.values())) > SIZE:
        raise ValueError("assets exceed ESP size")
    return files


def space(esp):
    """Count data clusters, not 8 MiB minus nominal payload sizes."""
    if len(esp) != SIZE or esp[510:512] != b"\x55\xaa":
        raise ValueError("expected an 8 MiB FAT16 fixture")
    sector, cluster, reserved, copies, entries, total, _, sectors = struct.unpack_from("<HBHBHHBH", esp, 11)
    if (sector != 512 or not cluster or cluster & (cluster-1) or copies != 2 or not reserved
            or not entries or not sectors or total * sector != SIZE):
        raise ValueError("unexpected boot geometry")
    data = reserved + copies * sectors + (entries * 32 + sector - 1) // sector
    count = (total-data) // cluster
    if not 4085 <= count <= 65524 or 2*(count+2) > sector*sectors:
        raise ValueError("invalid FAT16 capacity")
    start = reserved * sector
    length = sectors * sector
    if esp[start:start+length] != esp[start+length:start+2*length]:
        raise ValueError("FAT copies disagree")
    free = struct.unpack_from(f"<{count}H", esp, start+4).count(0)
    return free * sector * cluster


def verify(files, reference):
    for path, data in reference.items():
        if files.get(path) != data:
            raise ValueError(f"missing or mismatched {path}")


def inspect(path, profile, kernel, recovery):
    if not path.is_file() or path.stat().st_size != SIZE:
        raise ValueError("expected a regular ESP fixture, not a device or whole disk")
    version, digest = (TOOLS / "limine/VERSION").read_text().splitlines()[0].split()
    archive = TOOLS.parent / "vendor" / f"limine-{version}.tar.xz"
    if hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
        raise ValueError("Limine archive differs from pin")
    with tarfile.open(archive) as tar:
        loaders = {name: tar.extractfile("limine-binary/" + name).read() for name in LOADERS}
    kernel, recovery = kernel.read_bytes(), recovery.read_bytes()
    bios = packed_disk.FEATURE in kernel
    data = path.read_bytes()
    free = space(data)
    with tempfile.TemporaryDirectory() as tmp:
        copy = Path(tmp) / "esp"
        copy.write_bytes(data)
        def read(name):
            return subprocess.check_output(["mtype", "-i", copy, "::" + name])
        # Retain support for the pinned upstream development ESP. For the
        # x86 build, derive an independent reference from the pinned source
        # and patches. Never take a loader from the ESP as a build input.
        if bios or read("EFI/BOOT/BOOTX64.EFI") != expected(
                profile, kernel, recovery, loaders)["EFI/BOOT/BOOTX64.EFI"]:
            out = Path(tmp) / "limine"
            subprocess.run(["bash", TOOLS / "limine-x86/build.sh", out],
                           env=dict(os.environ, MAKEFLAGS="-j4"), check=True)
            loaders["BOOTX64.EFI"] = (out / "BOOTX64.EFI").read_bytes()
            if bios:
                loaders["limine-bios.sys"] = (out / "limine-bios.sys").read_bytes()
                stages = runpy.run_path(str(TOOLS / "build-esp.py"))["bios_stages"](out / "limine")
                reserved = struct.unpack_from("<H", data, 14)[0]
                if data[512:reserved * 512] != stages:
                    raise ValueError("incorrect reserved BIOS stages")
        reference = expected(profile, kernel, recovery, loaders)
        files = {name: read(name) for name in reference}
        if bios and packed_disk.unpack(files["boot/recovery.img"]) != recovery:
            raise ValueError("wrong recovery disk contents")
    verify(files, reference)
    for name, content in files.items():
        print(f"{name} {len(content)} bytes {hashlib.sha256(content).hexdigest()}")
    print(f"PASS {profile}: {free} free bytes, {SIZE - free} allocated or reserved, no input writes")


def host_check():
    test = TestCase()
    kernel, recovery = b"\x7fELF\x02\x01" + bytes(12) + b"\x3e" + bytes(45), b"recovery"
    loaders = {name: name.encode() + SIGNATURE + b"0"*128 for name in LOADERS}
    files = expected("desktop", kernel, recovery, loaders)
    verify(files, files)
    for path, content in files.items():
        for bad in (None, content[:-1], content + b"\0", bytes([content[0] ^ 1]) + content[1:]):
            with test.assertRaises(ValueError):
                verify(files | {path: bad}, files)
    with test.assertRaises(ValueError):
        verify(files, expected("server", kernel, recovery, loaders))
    for elf, root, efi in ((kernel + bytes(SLOT), recovery, loaders), (kernel, b"", loaders),
                           (kernel[:18] + b"\xb7" + kernel[19:], recovery, loaders),
                           (b"", recovery, loaders), (kernel, recovery, {})):
        with test.assertRaises(ValueError):
            expected("desktop", elf, root, efi)
    esp = bytearray(SIZE)
    struct.pack_into("<HBHBHHBH", esp, 11, 512, 1, 1, 2, 512, 16384, 248, 64)
    esp[510:512] = b"\x55\xaa"
    test.assertEqual(space(esp), (16384-1-128-32)*512)
    esp[516] = 1
    with test.assertRaises(ValueError):
        space(esp)
    print("host check: both slots, config, loaders, recovery, sizes, profile and FAT copies")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--host-check", action="store_true")
    cli.add_argument("--esp", type=Path)
    cli.add_argument("--profile", choices=("desktop", "server"))
    cli.add_argument("--kernel", type=Path)
    cli.add_argument("--recovery", type=Path)
    args = cli.parse_args()
    inputs = args.esp, args.profile, args.kernel, args.recovery
    if args.host_check and not any(inputs):
        host_check()
    elif all(inputs) and not args.host_check:
        inspect(*inputs)
    else:
        cli.error("supply --host-check or --esp, --profile, --kernel and --recovery")
