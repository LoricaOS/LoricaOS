#!/usr/bin/env python3
"""Time real x86-64 ISO boots, including QEMU startup and firmware.

For installed drives use test-installer.py --signin-boots N --boot-timings …
to measure a fresh install, repeat boots and authenticated sessions separately.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import selectors
from statistics import median
import subprocess
import time


MARKERS = {
    "firmware_start_efi": b"BdsDxe: starting Boot",
    "kernel_serial": b"[SERIAL] OK:",
    "framebuffer": b"[FB] OK:",
    "pci": b"[PCIE] OK:",
    "mounted": b"[EXT2] OK: mounted ",
    "kernel": b"[BOOT] kernel init:",
    "vigil": b"ms vigil-enter",
    "services": b"ms services-spawned",
    "greeter": b"[BASTION] greeter ready",
    "lumen": b"ms lumen-enter",
    "wallpaper": b"ms lumen-wallpaper",
    "compositor": b"[LUMEN] ready",
    "dock": b"[DOCK] ready",
    "shell": b"[SHELL] ready",
    "panels": b"ms lumen-panels",
    "sshd": b"[SSHD] listening",
    "login": b"login: ",
}


def boot(command, required, timeout):
    marks = {}
    data = bytearray()
    # Keep a suffix for markers crossing read boundaries. Bound the amount
    # of data searched so a noisy console doesn't slow the measurement.
    retain = max(map(len, MARKERS.values()))
    start = time.monotonic_ns()
    proc = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                            bufsize=0)
    try:
        with selectors.DefaultSelector() as reader:
            reader.register(proc.stdout, selectors.EVENT_READ)
            while True:
                left = timeout - (time.monotonic_ns() - start) / 1e9
                if left <= 0 or not reader.select(left):
                    break
                chunk = os.read(proc.stdout.fileno(), 65536)
                now = round((time.monotonic_ns() - start) / 1e6, 3)
                if not chunk:
                    break
                offset = max(0, len(data) - retain)
                data.extend(chunk)
                if data.find(b"PANIC", offset) >= 0:
                    break
                for name, text in MARKERS.items():
                    if name not in marks and data.find(text, offset) >= 0:
                        marks[name] = now
                if required <= marks.keys():
                    if "panels" in required:
                        marks["clients_ready"] = max(marks[key] for key in ("compositor", "dock", "shell"))
                    marks["ready"] = max(marks[key] for key in required)
                    return marks
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        proc.stdout.close()
    missing = sorted(required - marks.keys())
    raise RuntimeError(f"Boot failed, missing {missing}\n{data[-1600:].decode(errors='replace')}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--boots", "-n", type=int, default=10)
    parser.add_argument("--cpus", type=int, default=2)
    parser.add_argument("--accel", choices=("tcg", "kvm"), default="tcg")
    parser.add_argument("--uefi", action="store_true", help="use fresh OVMF variables each boot")
    parser.add_argument("--ovmf", type=Path, default=Path("/usr/share/OVMF"))
    parser.add_argument("--server", action="store_true", help="wait for SSH and a console login prompt")
    parser.add_argument("--require-panels", action="store_true",
                        help="also wait for Lumen to present both panels (new desktop builds)")
    parser.add_argument("--timeout", type=int, default=60)
    parser.add_argument("--output", type=Path, help="write all samples and parameters as JSON")
    args = parser.parse_args()
    if min(args.cpus, args.boots, args.timeout) < 1:
        parser.error("cpus, boots and timeout must be positive")

    required = {"sshd", "login"} if args.server else {"compositor", "dock", "shell"}
    if args.require_panels:
        if args.server:
            parser.error("--require-panels needs a desktop image")
        required.add("panels")
    command = ["qemu-system-x86_64", "-machine", "q35", "-accel", args.accel,
               "-cpu", "host" if args.accel == "kvm" else "max",
               "-smp", str(args.cpus), "-m", "1536M", "-vga", "std", "-nic", "none",
               "-object", "rng-random,id=rng0,filename=/dev/urandom",
               "-device", "virtio-rng-pci,rng=rng0", "-cdrom", str(args.iso.resolve()),
               "-boot", "order=d", "-display", "none", "-serial", "stdio",
               "-monitor", "none", "-no-reboot"]
    if args.uefi:
        command += ["-drive", f"if=pflash,unit=0,format=raw,readonly=on,file={args.ovmf}/OVMF_CODE_4M.fd",
                    "-drive", f"if=pflash,unit=1,format=raw,snapshot=on,file={args.ovmf}/OVMF_VARS_4M.fd"]

    version = subprocess.check_output([command[0], "--version"], text=True).splitlines()[0]
    digest = hashlib.sha256()
    with args.iso.open("rb") as image:
        for chunk in iter(lambda: image.read(1024 * 1024), b""):
            digest.update(chunk)
    print(f"{version}, {args.accel}, {args.cpus} CPUs, waiting for {sorted(required)}")
    boots = []
    for i in range(args.boots):
        marks = boot(command, required, args.timeout)
        boots.append(marks)
        print(f"{i+1:3}: {marks['ready']:.3f} ms", flush=True)
    times = sorted(row["ready"] for row in boots)
    summary = dict(min=times[0], median=median(times), p95=times[math.ceil(.95*len(times))-1],
                   max=times[-1])
    print("  ".join(f"{k} {v:.3f} ms" for k, v in summary.items()))
    if args.output:
        report = dict(units="ms", clock="host monotonic from QEMU launch", qemu=version,
                      command=command, sha256=digest.hexdigest(), required=sorted(required),
                      boots=boots, summary=summary)
        args.output.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
