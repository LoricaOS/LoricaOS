#!/usr/bin/env python3
"""Repeat the Pass 00 wall-clock and host process measurements, one VM at a time."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import runpy
import subprocess
import tempfile
import time

from qemu_guest import qemu

Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]


def usage(pid):
    # Linux ps rounds CPU time to whole seconds, too coarse for a 5 s sample.
    proc = Path(f"/proc/{pid}/stat")
    if proc.exists():
        fields = proc.read_text().rsplit(")", 1)[1].split()
        return ((int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK"),
                int(fields[21]) * os.sysconf("SC_PAGE_SIZE") / 2**20)
    cpu, rss = subprocess.check_output(
        ["ps", "-p", str(pid), "-o", "time=,rss="], text=True).split()
    seconds = 0
    for part in cpu.split(":"):
        seconds = 60 * seconds + float(part)
    return seconds, int(rss) / 1024


def measure(iso, mode, directory):
    start = time.monotonic()
    with qemu(directory, "boot", ["-accel", "tcg", "-cdrom", str(iso), "-boot", "order=d"]) as vm:
        if mode == "server":
            vm.expect("login:")
        else:
            vm.expect("[BASTION] greeter ready")
            if mode == "desktop":
                print(f"greeter={time.monotonic()-start:.2f}s", end=" ")
                vm.keys(":live", "tab", ":live", "ret")
            for service in ("LUMEN", "SHELL", "DOCK"):
                vm.offset = 0
                vm.expect(f"[{service}] ready", 30)
        ready = time.monotonic() - start
        time.sleep(2)
        before, _ = usage(vm.pid)
        begin = time.monotonic()
        time.sleep(5)
        after, rss = usage(vm.pid)
        cpu = (after - before) * 100 / (time.monotonic() - begin)
        print(f"ready={ready:.2f}s rss={rss:.1f}MiB cpu={cpu:.1f}%", end="")
        if mode != "server":
            ui = Desktop(vm, None)
            vm.keys("esc")
            time.sleep(.5)
            dock = re.search(rb"\[DOCK\] item=files .*?cx=(\d+) cy=(\d+)", vm.log.read_bytes())
            if not dock:
                raise RuntimeError("No Files launcher")
            # Same overlap point as test-desktop.py, including the old About tile.
            ui.move(int(dock[1]) - 16, int(dock[2]))
            initial = ui.screen()
            start = time.monotonic()
            vm.command("mouse_button 1")
            time.sleep(.12)
            vm.command("mouse_button 0")
            vm.expect("[FILES] connected", 8)
            # Require a changed client area, not a clock tick or dock highlight.
            def sample(frame):
                return b"".join(frame[(y*1280+440)*3:(y*1280+840)*3:12]
                                for y in range(280, 520, 4))

            previous = sample(initial)
            while sum(a != b for a, b in zip(previous, sample(ui.screen()))) < 3000:
                if time.monotonic() - start > 8:
                    raise RuntimeError("No visible Files window")
                time.sleep(.05)
            print(f" files={time.monotonic()-start:.2f}s", end="")
        print(flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("server", "desktop", "autologin"),
                        help="desktop types the live login; autologin waits for the live session")
    parser.add_argument("iso", type=Path)
    parser.add_argument("--runs", type=int, default=3)
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("at least one run required")
    with args.iso.open("rb") as f:
        print(args.iso.name, args.iso.stat().st_size, hashlib.file_digest(f, "sha256").hexdigest())
    for _ in range(args.runs):
        with tempfile.TemporaryDirectory() as tmp:
            measure(args.iso.resolve(), args.mode, Path(tmp))
