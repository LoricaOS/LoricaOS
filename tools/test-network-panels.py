#!/usr/bin/env python3
"""Compare live network text regions, not the changing desktop clock.

Run against the standard 1280x800 autologin development ISO. No disk,
forwarding, host adapter, DNS query or external network is required.
"""
import argparse
from pathlib import Path
import runpy
import shutil
import tempfile
import time

from qemu_guest import qemu

Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]


def exercise(guest, captures):
    ui = Desktop(guest, captures)

    def sample(box):
        x, y, w, h = box
        rgb = ui.screen()
        return b"".join(rgb[(i*1280+x)*3:(i*1280+x+w)*3] for i in range(y, y+h))

    def cycle(name, box):
        # Compare the address/status label only. In particular, changes in
        # focus, the pointer, the clock or the dock must not satisfy the test.
        time.sleep(.6)
        baseline = sample(box)
        ui.screen(name + "-before")
        for up in (False, True):
            guest.offset = guest.log.stat().st_size
            state = "up" if up else "down"
            reply = guest.command("set_link card " + ("on" if up else "off"))
            if b"Error" in reply or b"not found" in reply:
                raise RuntimeError(f"{name}: {reply!r}")
            guest.expect("[DHCP] link " + state, 8)
            guest.expect("[DHCP] acquired 10.0.2.15/24" if up else
                         "[NET] configured: 0.0.0.0/0 gw 0.0.0.0", 8)
            deadline = time.monotonic() + 2
            while True:
                current = sample(box)
                changed = sum(x != y for x, y in zip(baseline, current))
                if (up and not changed) or (not up and changed > 200):
                    break
                if time.monotonic() >= deadline:
                    ui.screen(name + "-failure")
                    raise RuntimeError(f"{name} {state}: {changed} channels differ from lease")
                time.sleep(.1)
            ui.screen(f"{name}-{state}")
        print(f"{name}: PASS (down changed the label, up restored its exact pixels)")

    guest.expect("[DOCK] ready", 45)
    guest.keys("esc")
    time.sleep(1.6)
    if b"[DHCP] acquired 10.0.2.15/24" not in guest.log.read_bytes():
        raise RuntimeError("Expected a local lease before panel checks")
    guest.command("mouse_move 65 80")
    time.sleep(.4)
    ui.click(1220, 17)
    cycle("controls", (1000, 93, 230, 46))
    ui.click(1110, 110)
    guest.expect("[NETMAN] connected", 10)
    cycle("netman", (359, 147, 465, 82))
    guest.keys("esc")
    guest.expect("[NETMAN] exit", 8)
    time.sleep(.45)
    guest.keys("alt-spc", ":settings", "ret")
    guest.expect("[SETTINGS] connected", 10)
    guest.keys("ctrl-f", ":network", "ret")
    guest.expect("[SETTINGS] page=Network", 8)
    cycle("settings", (525, 175, 393, 59))
    guest.keys("right", "right", "right", "ret")
    guest.expect("[IPCONFIG] ready adapter=1", 8)
    cycle("configure", (370, 223, 559, 38))


def dual(guest, captures):
    """Watch a real preferred-interface switch, not just a status change."""
    ui = Desktop(guest, captures)

    def region(name, box):
        time.sleep(.6)
        rgb = ui.screen(name)
        x, y, w, h = box
        return b"".join(rgb[(i*1280+x)*3:(i*1280+x+w)*3] for i in range(y, y+h))

    guest.expect("[DOCK] ready", 45)
    guest.keys("esc")
    time.sleep(1.6)
    for i in (1, 2):
        if f"acquired 10.8.{i}.15/24".encode() not in guest.log.read_bytes():
            raise RuntimeError(f"missing lease on LAN {i}")
    guest.keys("alt-spc", ":netman", "ret")
    guest.expect("[NETMAN] connected", 10)
    panel = (295, 237, 351, 285)
    preferred = region("primary", panel)
    guest.command("set_link card off")
    guest.expect("0.0.0.0/0 gw 0.0.0.0 dev eth0", 8)
    time.sleep(1)
    secondary = region("secondary", panel)
    guest.keys("i")
    guest.expect("[IPCONFIG] ready adapter=1", 8)
    label = (380, 228, 406, 32)
    initial = region("editor-eth1", label)
    guest.keys("n")
    guest.expect("[IPCONFIG] loaded", 8)
    other = region("editor-eth0", label)
    guest.keys("n")
    guest.expect("[IPCONFIG] loaded", 8)
    again = region("editor-eth1-again", label)
    guest.keys("o", "ctrl-s")
    region("review-eth1", label)
    guest.keys("esc", "esc")
    guest.command("set_link card on")
    guest.expect("acquired 10.8.1.15", 8)
    time.sleep(1)
    restored = region("restored", panel)
    for name, before, after, back in (("preferred", preferred, secondary, restored),
                                      ("editor", initial, other, again)):
        if sum(a != b for a, b in zip(before, after)) < 500 or before != back:
            raise RuntimeError(f"{name}: labels did not change and return")
    print("Dual adapter: PASS (automatic failover, editor selection and return)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path)
    parser.add_argument("--dual", action="store_true")
    args = parser.parse_args()
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    opts = ["-cdrom", str(args.iso.resolve()), "-boot", "order=d",
            "-netdev", "user,id=n,restrict=on,ipv6=off",
            "-device", "e1000,netdev=n,id=card,mac=52:54:00:12:34:56"]
    if args.dual:
        opts = opts[:4]
        for i, model in enumerate(("virtio-net-pci", "e1000"), 1):
            name = "card" if i == 1 else "backup"
            opts += ["-netdev", f"user,id=n{i},net=10.8.{i}.0/24,restrict=on,ipv6=off",
                     "-device", f"{model},id={name},netdev=n{i},mac=52:54:00:12:34:5{i}"]
    with tempfile.TemporaryDirectory() as tmp, qemu(Path(tmp), "panels", opts) as guest:
        try:
            (dual if args.dual else exercise)(guest, args.captures)
        finally:
            if args.captures:
                shutil.copyfile(guest.log, args.captures / "panels.log")
