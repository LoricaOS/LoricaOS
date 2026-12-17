#!/usr/bin/env python3
"""Interrupt foreground jobs on a diskless LoricaOS live image.

Run once on the server ISO and once with --desktop on the v2 desktop ISO.
Use a blocking shell read on the serial console, or a conditional sleep
on a graphical PTY or a process-traced boot. Interrupt it with Ctrl+C.
"""
import argparse
from pathlib import Path
import shutil
import tempfile

from job_control import check_session
from qemu_guest import qemu


def run(args):
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp, qemu(
            Path(tmp), "session", ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
        try:
            if args.desktop:
                vm.expect("[DOCK] ready")
            else:
                vm.expect("login:")
                vm.keys(":live", "ret")
                vm.expect("password:")
                vm.keys(":live", "ret")
                vm.expect("[STSH] ready")
            check_session(vm, args.desktop, "live", args.captures)
        finally:
            if args.captures:
                shutil.copyfile(vm.log, args.captures / ("desktop.log" if args.desktop else "server.log"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--desktop", action="store_true")
    parser.add_argument("--captures", type=Path)
    args = parser.parse_args()
    if not args.iso.is_file():
        parser.error("expected a live ISO")
    try:
        run(args)
    except (RuntimeError, OSError) as error:
        raise SystemExit(f"job control: FAIL: {error}")
