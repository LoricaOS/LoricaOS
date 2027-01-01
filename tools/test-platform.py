#!/usr/bin/env python3
"""Two cold boots of a private copy of a microVM or ARM64 image.

For ARM64 use the kernel-only boot.iso plus the untrimmed rootfs.ext2,
not the RAM-backed live ISO. Pass --live to test a live ISO separately.
Never attach a user disk. A workload pass is not a clean filesystem result.
"""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from catalog_guest import file_bytes
from qemu_guest import machine


def inputs(path):
    if not path.is_file():
        raise ValueError(f"expected a regular file: {path}")
    with path.open("rb") as f:
        print(hashlib.file_digest(f, "sha256").hexdigest(), path, flush=True)
    return str(path.resolve())


def exercise(args, work):
    arm = args.profile != "microvm"
    desktop = args.profile == "arm64-desktop"
    disk = work / "root.ext2"
    if arm:
        iso = args.live or args.image / "boot.iso"
        command = ["qemu-system-aarch64", "-machine", "virt,gic-version=3,acpi=off",
                   "-cpu", "cortex-a72", "-m", "2048M", "-bios", inputs(args.firmware),
                   "-cdrom", inputs(iso)]
        if desktop:
            command += ["-device", "virtio-gpu-pci", "-device", "virtio-keyboard-pci",
                        "-device", "virtio-mouse-pci"]
        device = "virtio-blk-pci"
    else:
        command = ["qemu-system-x86_64", "-machine", "microvm", "-m", "512M",
                   "-kernel", inputs(args.image / "aegis-microvm.elf"),
                   "-append", "boot=text console=ttyS0"]
        device = "virtio-blk-device"
    if not args.live:
        shutil.copyfile(inputs(args.image / "rootfs.ext2"), disk)
        command += ["-drive", "id=root,file=root.ext2,format=raw,if=none",
                    "-device", device + ",drive=root"]
    command += ["-nodefaults", "-global", "virtio-mmio.force-legacy=false",
                "-object", "rng-random,id=rng0,filename=/dev/urandom",
                "-device", "virtio-rng-device,rng=rng0"]
    user, password = ("river", "testpass") if arm else ("live", "live")
    witness = f"home/{user}/" + ("untitled.txt" if desktop else "witness")
    expected = b"armnote" if desktop else b"servernote\n"
    for boot in ("first", "restart"):
        first = boot == "first"
        with machine(work, boot, command, serial=True) as (vm, port):
            def send(data):
                port.write(data)
                port.flush()

            def line(text):
                for c in text + "\r":
                    send(c.encode())
                    time.sleep(.05)

            vm.expect("mounted ramdisk0" if args.live else "mounted vblk0", 90)
            if arm and first:
                for prompt, text in [("Username:", user), ("Password:", password),
                                     ("Confirm password:", password)]:
                    vm.expect(prompt, 30)
                    line(text)
                vm.expect("LoricaOS configured.", 30)
            if desktop:
                vm.expect("[BASTION] greeter ready", 40)
                time.sleep(.6)
                vm.keys(":" + user, "tab", ":" + password, "ret")
                vm.expect("[DOCK] ready", 45)
                time.sleep(1)
                # Use the serial escape sequence, not an unverified
                # VirtIO Alt chord. Login above uses the VirtIO keyboard.
                send(b"\x1b ")
                time.sleep(.8)
                line("editor")
                if not first:
                    vm.expect(f"[EDIT] opened /{witness} (7 bytes)", 20)
                vm.expect("[EDIT] connected", 20)
                time.sleep(.7)
                if first:
                    send(expected + b"\x13")
                    vm.expect(f"[EDIT] saved /{witness}", 20)
                time.sleep(.7)
                if args.captures:
                    vm.command(f"screendump {boot}.ppm")
                send(b"\x1b")
                vm.expect("[EDIT] exit", 15)
            else:
                vm.expect("login:", 30)
                line(user)
                vm.expect("password:", 15)
                line(password)
                vm.expect("[STSH] ready", 30)
                vm.expect("loricaos:~", 10)
                if first:
                    line("echo servernote > witness")
                    vm.expect("loricaos:~", 10)
                    line("sync")
                    vm.expect("loricaos:~", 10)
                line("cat witness")
                vm.expect("\nservernote", 10)
                vm.expect("loricaos:~", 10)
                if arm:
                    # Use a dummy argument so curl exercises argv scrubbing
                    # on the actual Aegis stack. No network access required.
                    line(f"curl -fsS -u probe: file:///{witness}")
                    vm.expect("\nservernote", 15)
                    vm.expect("loricaos:~", 10)
                line("uname")
                vm.expect("\nAegis", 10)
                vm.expect("loricaos:~", 10)
            log = vm.log.read_bytes()
            if b"PANIC" in log or (not first and b"first boot: Configure" in log):
                raise RuntimeError("panic or unexpected repeated setup")
            for message in log.splitlines():
                if b"[VIGIL-ERROR]" in message or b"no job control" in message:
                    print("REVIEW:", message.decode(errors="replace"))
        if args.live:
            print("Live workload passed (RAM only; no persistence test)")
            return
        if file_bytes(disk, witness) != expected:
            raise RuntimeError(f"{boot}: unexpected bytes in /{witness}")
        if arm and file_bytes(disk, "etc/aegis/configured") != b"1\n":
            raise RuntimeError("missing first-boot marker")
        print(f"{boot}: workload and /{witness} bytes passed", flush=True)
    result = subprocess.run(["e2fsck", "-fn", disk])
    if result.returncode:
        raise SystemExit(f"{args.profile}: filesystem check failed (e2fsck status {result.returncode})")
    print("Read-only filesystem check passed")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("profile", choices=["microvm", "arm64-server", "arm64-desktop"])
    cli.add_argument("image", type=Path, help="directory containing the extracted images")
    cli.add_argument("--firmware", type=Path, help="ARM64 UEFI code")
    cli.add_argument("--live", type=Path, metavar="ISO", help="ARM64 RAM boot instead of two disk boots")
    cli.add_argument("--captures", type=Path)
    args = cli.parse_args()
    if args.profile != "microvm" and not args.firmware:
        cli.error("ARM64 requires --firmware")
    if args.profile == "microvm" and (args.firmware or args.live):
        cli.error("microVM boots directly, without firmware or ISO")
    if args.captures:
        args.captures.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        try:
            exercise(args, work)
        finally:
            if args.captures:
                for glob in ("*.log", "*.ppm"):
                    for path in work.glob(glob):
                        shutil.copyfile(path, args.captures / path.name)


if __name__ == "__main__":
    main()
