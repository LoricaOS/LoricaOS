#!/usr/bin/env python3
"""Drive System Monitor in a fresh, diskless LoricaOS desktop guest."""
import argparse
from pathlib import Path
import re
import shutil
import tempfile
import time

from qemu_guest import qemu


def exercise(vm, args):
    def shot(name):
        time.sleep(.5)
        path = vm.log.parent / (name + ".ppm")
        vm.command(f"screendump {path.name}")
        magic, size, depth, pixels = path.read_bytes().split(b"\n", 3)
        assert magic == b"P6" and depth == b"255"
        width, height = map(int, size.split())
        assert len(pixels) == width * height * 3
        return pixels

    def launch(name, tag):
        vm.keys("alt-spc", ":" + name, "ret")
        vm.expect("[" + tag + "] connected", 15)
        time.sleep(.5)

    vm.expect("[BASTION] greeter ready", 60)
    vm.keys(":live", "tab", ":live", "ret")
    vm.expect("[DOCK] ready", 20)
    time.sleep(1.2)
    vm.keys("esc")
    vm.command("mouse_move 420 160")
    if args.failure:
        launch("sysmon", "SYSMON")
    else:
        # Leave one ordinary app open for a safe, cancel-only selection test.
        launch("calc", "CALC")
        # "system" also matches Storage's "filesystem" keyword. Enter must
        # choose the exact page and its System Monitor link must work.
        launch("settings", "SETTINGS")
        vm.keys("ctrl-f", ":system", "ret")
        vm.expect("[SETTINGS] page=System", 6)
        # Select by name: the simulation-only build has an extra header
        # control before Monitor. The actual System page link must open it.
        vm.keys("ctrl-f", ":monitor", "ret")
        vm.expect("[SETTINGS] page=System", 6)
        vm.keys("ret")
        vm.expect("[SYSMON] connected", 10)
    first = shot("monitor")
    log = vm.log.read_bytes()
    match = re.search(rb"\[SYSMON\] connected (\d+x\d+) tasks=(\d+) services=(\d+) issues=(\d+)", log)
    assert match, log[-512:]
    assert int(match[2]) > 1 and int(match[3]) >= 3, match.groups()
    if args.failure:
        assert b"[VIGIL-ERROR] monitor-check: exited with status 127" in log
        assert int(match[4]) == 1 and b"[SYSMON] services" in log
        vm.keys("ctrl-f", ":monitor", "ret")
        vm.expect("[SYSMON] matches=1", 5)
        shot("failure")
        vm.keys("ctrl-c")
        vm.expect("[SYSMON] copied service", 5)
        vm.keys("esc", "esc")
        vm.expect("[SYSMON] exit", 8)
        # The clipboard must carry the actual failure, not just select a row.
        launch("editor", "EDIT")
        vm.keys("ctrl-v", "ctrl-s")
        vm.expect("[EDIT] saved /home/live/untitled.txt", 10)
        shot("copied")
        vm.keys("esc")
        vm.expect("[EDIT] exit", 8)
        launch("terminal", "TERM")
        from job_control import interrupt
        interrupt(vm, "diagnostic", "grep monitor-check untitled.txt && grep 127 untitled.txt && sleep 30")
    else:
        assert int(match[4]) == 0 and b"[VIGIL-ERROR]" not in log
        vm.keys("spc")
        vm.expect("[SYSMON] paused", 5)
        a = shot("paused")
        time.sleep(1.2)
        b = shot("paused-again")
        # Only the desktop clock may change outside the client.
        width = int((vm.log.parent / "paused.ppm").read_bytes().split(b"\n", 2)[1].split()[0])
        assert a[width*64*3:] == b[width*64*3:]
        vm.keys("spc")
        vm.expect("[SYSMON] resumed", 5)
        vm.keys("ctrl-f", ":calculator", "ret")
        vm.expect("[SYSMON] matches=1", 5)
        vm.keys("k")
        vm.expect("[SYSMON] confirming calculator", 5)
        shot("confirm")
        vm.keys("ret")  # Cancel is the default.
        vm.expect("[SYSMON] cancelled", 5)
        vm.keys("esc", "2")
        vm.expect("[SYSMON] services", 5)
        assert shot("services") != first
        vm.keys("ctrl-f", ":dock", "ret")
        vm.expect("[SYSMON] matches=1", 5)
        vm.keys("ctrl-c")
        vm.expect("[SYSMON] copied service", 5)
        vm.keys("esc", "1")
        vm.expect("[SYSMON] processes", 5)
        shot("history")
        vm.keys("esc")
        vm.expect("[SYSMON] exit", 8)
        # Client exit precedes the compositor restoring keyboard focus.
        shot("settings-return")
        vm.keys("esc")
        vm.expect("[SETTINGS] exit", 8)
        shot("calculator-return")
        vm.keys("esc")
        vm.expect("[CALC] exit", 8)
        assert b"requested termination" not in vm.log.read_bytes()
        launch("terminal", "TERM")
    vm.line("vigictl status")
    shot("terminal")
    assert b"PANIC" not in vm.log.read_bytes()
    print(match[1].decode(), "PASS:", "failure identified, copied and verified" if args.failure
          else "processes, pause, search, cancel, services, clipboard and resume")


def main():
    if not __debug__:
        raise SystemExit("Assertions required")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--failure", action="store_true",
                        help="expect a separate image with the monitor-check failure fixture")
    parser.add_argument("--captures", type=Path)
    args = parser.parse_args()
    if not args.iso.is_file():
        parser.error("expected a live desktop ISO")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        try:
            with qemu(work, "monitor", ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
                exercise(vm, args)
        finally:
            if args.captures:
                args.captures.mkdir(parents=True, exist_ok=True)
                for f in [*work.glob("*.ppm"), *work.glob("*.log")]:
                    shutil.copyfile(f, args.captures / f.name)


if __name__ == "__main__":
    main()
