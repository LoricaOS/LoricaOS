#!/usr/bin/env python3
"""14.3B2: switch installed desktop accounts in one disk-only UEFI boot.

Use an autologin development desktop ISO, OVMF pair and the prerequisites of
session_accounts.py. Setup and useradd create the only two test identities.
No existing disk, host display, network or caller-supplied credentials.
"""
import argparse
from contextlib import suppress
from pathlib import Path
import re
import tempfile
import time

from catalog_guest import file_bytes
from job_control import interrupt, interrupt_started
from qemu_guest import Guest, qemu
from session_accounts import (MARKER, PASSWORDS, PRIMARY, SECONDARY, check_accounts,
                              check_boot, check_jobs, check_owner, installed_primary, installer, jobs)


VISITS = (("first", PRIMARY), ("second", SECONDARY), ("back", PRIMARY))
WALL = {PRIMARY: 3, SECONDARY: 1}  # Accent gradient and Solid


def ready(vm, start, timeout=45):
    # On 14.2J the second Lumen announced ready even after bind failed.
    # Require a fresh listener and both panels, in either arrival order.
    required = (b"[LUMEN-SRV] listening on /run/lumen.sock", b"[LUMEN] ready",
                b"[SHELL] ready", b"[DOCK] ready")
    until = time.monotonic() + timeout
    while True:
        output = vm.log.read_bytes()[start:]
        for marker in (b"[LUMEN-SRV] bind(", b"[BASTION] display bind failed",
                       b"[LUMEN-SRV] display listener failed", b"sign-in declined",
                       b"VIGIL-ERROR", b"PANIC", b"[BASTION] greeter ready"):
            if marker in output:
                raise RuntimeError(f"desktop handoff failed: {marker.decode()}")
        missing = [m.decode() for m in required if m not in output]
        if not missing:
            vm.offset = start + len(output)
            return
        if time.monotonic() >= until:
            raise RuntimeError(f"missing fresh desktop markers: {missing}")
        time.sleep(.1)


def confirm_sign_out(vm):
    vm.offset = vm.log.stat().st_size
    vm.keys("ctrl-alt-q")
    vm.expect("[LUMEN] confirm sign-out", 10)
    vm.keys("tab", "ret")


def sign_out(vm, pending=False):
    confirm_sign_out(vm)
    if pending:
        vm.expect("[LUMEN] terminal job wait unresolved", 8)
        vm.expect("[BASTION] reviewed logout needs scope drain", 8)
        vm.expect("/bin/sleep killed by signal 15\r\n", 8)
        vm.expect("[VIGIL] bastion scope drained generation=", 8)
        return
    vm.expect("[LUMEN] signed out", 15)
    vm.expect("[BASTION] session ended", 15)


def live_turnover(iso, captures):
    """Outlast the greeter's five retries, then restart it from a session."""
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        with qemu(work, "turnover", ["-cdrom", str(iso.resolve()), "-boot", "order=d"]) as vm:
            vm.expect("[BASTION] autologin OK", 60)
            ready(vm, vm.offset)
            time.sleep(.6)
            vm.keys("esc")
            for cycle in range(8):
                if cycle < 7:
                    sign_out(vm)
                else:
                    vm.keys("alt-spc", ":calc", "ret")
                    vm.expect("[CALC] connected", 12)
                    vm.keys("esc")
                    vm.expect("[CALC] exit", 10)
                    time.sleep(.5)
                    vm.keys("ctrl-alt-t")
                    time.sleep(.9)
                    vm.line("vigictl restart bastion")
                    vm.expect("[LUMEN] display manager disconnected", 15)
                vm.expect("[BASTION] greeter ready", 15)
                vm.keys(":live", "tab", ":live")
                start = vm.log.stat().st_size
                vm.keys("ret")
                ready(vm, start)
                time.sleep(.6)
                vm.keys("esc")
            vm.keys("alt-spc", ":calc", "ret")
            vm.expect("[CALC] connected", 12)
        check_boot(vm.log)
        log = vm.log.read_bytes()
        if captures:
            (captures / vm.log.name).write_bytes(log)
        if log.count(b"autologin OK") != 1 or log.count(b"[LUMEN] ready") != 9 or b"VIGIL-ERROR" in log:
            raise RuntimeError("unexpected autologin, extra desktop or service failure")
    print("PASS: seven live sign-outs, manual Bastion restart and Calculator after both")


def clipboard(vm, visit, user):
    """Paste before any copy, then prove the same paste path actually works."""
    vm.offset = vm.log.stat().st_size
    vm.keys("alt-spc", ":editor", "ret")
    vm.expect("[EDIT] connected", 20)
    vm.expect(f"file=/home/{user}/untitled.txt", 5)
    time.sleep(.5)
    for name in (visit, visit + "copy"):
        if name != visit:
            vm.keys("ctrl-a", "ctrl-c")
        # An unnamed document's Save As starts in the app's actual cwd.
        vm.keys("ctrl-n", "ctrl-v")
        time.sleep(.5)
        if name == visit:
            vm.keys(":" + visit)
        vm.keys("ctrl-g", "ctrl-u", ":" + name, "dot", ":txt", "ret")
        vm.expect(f"[EDIT] saved /home/{user}/{name}.txt (1 lines)", 10)
    vm.keys("esc")
    vm.expect("[EDIT] exit", 10)


def appearance(vm, args, name, light):
    """Check all three surfaces and sample bare wallpaper outside Settings."""
    time.sleep(1.6)
    frame = vm.log.parent / "appearance.ppm"
    frame.unlink(missing_ok=True)
    vm.command("screendump appearance.ppm")
    raw = frame.read_bytes()
    if args.captures:
        (args.captures / f"{name}.ppm").write_bytes(raw)
    magic, size, depth, rgb = raw.split(b"\n", 3)
    w, h = map(int, size.split())
    if magic != b"P6" or depth != b"255" or len(rgb) != w*h*3 or w < 1024:
        raise RuntimeError(f"{name}: unexpected installed desktop frame {size!r}")

    def pixel(x, y):
        i = (y*w+x)*3
        return rgb[i:i+3]

    # Same bar, dock and client probes as test-installer.settings_session.
    for x, y in ((w//2+80, 12), (w//2-175, h-67), (w//2-285, h//2)):
        if (sum(pixel(x, y)) > 385) != light:
            raise RuntimeError(f"{name}: expected light={light} at {x},{y}, got {pixel(x,y)!r}")
    return tuple(pixel(x, y) for y in (h//3, 2*h//3) for x in (40, w-40))


def settings(vm, args, visit, user, expected):
    vm.offset = vm.log.stat().st_size
    vm.keys("alt-spc", ":settings", "ret")
    vm.expect("[SETTINGS] connected", 30)
    before = appearance(vm, args, visit, visit == "back")
    if expected is not None and before != expected:
        raise RuntimeError(f"{visit}: expected wallpaper {expected}, got {before}")
    if visit != "back":
        if user == PRIMARY:
            vm.keys("right", "right", "ret")
            vm.expect("[SETTINGS] saved page=Appearance light=1", 10)
        # Search focuses Choose Picture, followed by the presets in index order.
        vm.keys("ctrl-f", ":wallpaper", "ret")
        vm.expect("[SETTINGS] page=Appearance", 10)
        vm.keys(*(["right"] * (WALL[user]+1)), "ret")
        vm.expect(f"[SETTINGS] saved page=Appearance light={int(user == PRIMARY)}", 10)
        vm.expect(f"wallpaper={WALL[user]}", 5)
        after = appearance(vm, args, visit + "-saved", user == PRIMARY)
        if after == before or after[::2] != after[1::2]:
            raise RuntimeError(f"{visit}: wallpaper preset did not replace the picture: {after}")
    vm.keys("esc")
    vm.expect("[SETTINGS] exit", 10)
    if visit == "first":
        return before, after


def provision(vm):
    # The PTY has no serial echo. As in the graphical installer lifecycle,
    # make the foreground witness conditional on successful authentication
    # and account creation. Never retry a credential on a timeout.
    start = vm.line(f"useradd {SECONDARY} && sleep 30")
    for user in (PRIMARY, SECONDARY, SECONDARY):
        time.sleep(1.2)
        vm.keys(":" + PASSWORDS[user], "ret")
    interrupt_started(vm, start, settle=1.5)
    print("useradd: secondary account created", flush=True)


def secondary_handoff(vm):
    # Disk Utility closes its first window and reconnects under the admin
    # principal. Verify only that handoff; never choose a disk action.
    vm.keys("alt-spc", ":disk", "ret")
    vm.expect("[DISKS] ready=0", 12)
    time.sleep(.6)
    vm.keys(":" + PASSWORDS[PRIMARY], "ret")
    vm.expect("[DISKS] ready=1", 15)
    time.sleep(.5)
    vm.keys("esc")
    time.sleep(.65)
    vm.keys("ctrl-alt-l")
    vm.expect("[BASTION] lock ready", 12)
    vm.keys(":" + PASSWORDS[SECONDARY], "ret")
    vm.expect("[LUMEN] session resumed", 15)
    time.sleep(.5)
    print("secondary: Disk Utility reconnect and locked-account resume verified", flush=True)


def terminal(vm, visit, user, exercise_jobs, pending):
    vm.offset = vm.log.stat().st_size
    vm.keys("alt-spc", ":term", "ret")
    vm.expect(f"[TERM] cwd=/home/{user}", 20)
    vm.expect("[TERM] connected", 10)
    time.sleep(.75)
    if visit == "first":
        provision(vm)
    # Guest.line doesn't shift uppercase letters. Record expanded values,
    # not a command echo or the host's own environment. Use a new file on
    # return so the first login's observations cannot stand in for the last.
    vm.keys(":echo")
    for variable in ("USER", "HOME"):
        vm.keys("spc", "shift-4", *("shift-" + c.lower() for c in variable))
    vm.line(f" $(whoami) $(pwd) > {visit}.env")
    time.sleep(.8)
    marker = f"echo {user}-note > {MARKER}"
    if visit == "back":
        marker = f"test $(cat {MARKER}) = {user}-note"
    vm.offset = vm.log.stat().st_size
    interrupt(vm, visit, f"{marker} && sync && sleep 30", settle=1.2)
    if exercise_jobs:
        jobs(vm, user, "terminal")
    vm.line("exit")
    vm.expect("[TERM] exit", 10)
    if exercise_jobs:
        time.sleep(.6)
        vm.keys("ctrl-alt-t")
        time.sleep(1)
        jobs(vm, user, "quick")
        if pending:
            vm.line("stsh -c 'echo armed > started && sleep 15 && echo finished > oldjob' &")
            time.sleep(.6)
            interrupt(vm, user, "test $(cat started) = armed && sync && sleep 30", settle=1.2)
        vm.keys("ctrl-alt-t")
        time.sleep(.5)


def check_visit(read, visit, user):
    root = f"home/{user}/"
    evidence = {f"{visit}.env": f"{user} /home/{user} {user} /home/{user}\n".encode(),
                f"{visit}.txt": visit.encode(), f"{visit}copy.txt": visit.encode()}
    for path, expected in evidence.items():
        data = read(root + path)
        if data != expected:
            raise RuntimeError(f"{root}{path}: expected {expected!r}, got {data!r}")
    prefs = (read(root + ".config/aegis/theme.conf") or b"").splitlines()
    for key, value in ((b"light=", b"on" if user == PRIMARY else b"off"),
                       (b"wallpaper=", str(WALL[user]).encode())):
        if [line for line in prefs if line.startswith(key)] != [key + value]:
            raise RuntimeError(f"{root}: expected preference {key + value!r}")


def run(work, args):
    with installer["boot"](work, args, False) as vm:
        try:
            vm.expect("[EXT2] OK: mounted vblk0p1")
            expected = {"first": None}
            for visit, user in VISITS:
                print(f"{visit}: waiting for Bastion, signing in {user}", flush=True)
                vm.expect("[BASTION] greeter ready", 90)
                vm.keys(":" + user, "tab", ":" + PASSWORDS[user])
                start = vm.log.stat().st_size
                vm.keys("ret")
                ready(vm, start)
                time.sleep(.6)
                vm.keys("esc")  # Welcome
                clipboard(vm, visit, user)
                walls = settings(vm, args, visit, user, expected[visit])
                if visit == "first":
                    expected["second"], expected["back"] = walls
                if user == SECONDARY:
                    secondary_handoff(vm)
                pending = args.scopes and visit != "back"
                terminal(vm, visit, user, args.jobs and visit != "back", pending)
                if visit != "back":
                    sign_out(vm, pending)
        except Exception:
            with suppress(OSError, RuntimeError):
                installer["capture"](vm, args, "failure")
            raise
    check_boot(vm.log)
    log = vm.log.read_bytes()
    for marker in (b"autologin OK", b"item=installer", b"sign-in declined", b"VIGIL-ERROR"):
        if marker in log:
            raise RuntimeError(f"unexpected installed diagnostic: {marker!r}")
    image = installer["check_disk"](work, work / "disk.raw", 512, False, True)
    check_accounts(image)
    if args.jobs:
        for user in (PRIMARY, SECONDARY):
            for surface in ("terminal", "quick"):
                check_jobs(image, user, surface)
    if args.scopes:
        drains = re.findall(rb"\[VIGIL\] bastion scope drained generation=(\d+)", log)
        if (len(drains) != 2 or not 0 < int(drains[0]) < int(drains[1])
                or log.count(b"[BASTION] greeter ready") != 3):
            raise RuntimeError("missing or repeated account switch generation")
        for user in (PRIMARY, SECONDARY):
            home = f"home/{user}/"
            check_owner(image, user, "/" + home + "started")
            if (file_bytes(image, home + "started") != b"armed\n"
                    or file_bytes(image, home + "oldjob") is not None):
                raise RuntimeError(f"missing start or late write by {user}")
        print("PASS: distinct scopes drained before both switches; no late writes in either home")
    for visit, user in VISITS:
        check_visit(lambda path: file_bytes(image, path), visit, user)
        for name in (f"{visit}.env", f"{visit}.txt", f"{visit}copy.txt", ".config/aegis/theme.conf"):
            check_owner(image, user, f"/home/{user}/{name}")
        print(f"{visit}: {user} USER, HOME, whoami, pwd, clipboard and preferences verified")


def host_check():
    """Exercise freshness and stopped-disk evidence rules without booting."""
    from unittest import TestCase
    test = TestCase()
    with tempfile.TemporaryDirectory() as tmp:
        log = Path(tmp) / "installed.log"
        vm = Guest(None, log, None)
        old = b"[SHELL] ready\n[BASTION] greeter ready\n"
        log.write_bytes(old + b"[LUMEN-SRV] listening on /run/lumen.sock\n[DOCK] ready\n[LUMEN] ready\n")
        with test.assertRaises(RuntimeError):
            ready(vm, len(old), .05)
        log.write_bytes(log.read_bytes() + b"[SHELL] ready\n")
        ready(vm, len(old), 1)
        log.write_bytes(log.read_bytes() + b"[LUMEN-SRV] bind(/run/lumen.sock) failed: errno=13\n")
        with test.assertRaisesRegex(RuntimeError, "bind"):
            ready(vm, len(old), 1)
    files = {"home/reed/second.env": b"reed /home/reed reed /home/reed\n",
             "home/reed/second.txt": b"second", "home/reed/secondcopy.txt": b"second",
             "home/reed/.config/aegis/theme.conf": b"light=off\nwallpaper=1\n"}
    check_visit(files.get, "second", SECONDARY)
    for path, bad in (("second.env", b"reed /home/river reed /home/reed\n"),
                      ("second.txt", b"firstsecond"), ("secondcopy.txt", b""),
                      (".config/aegis/theme.conf", b"light=off\nwallpaper=3\n")):
        with test.assertRaises(RuntimeError):
            check_visit((files | {"home/reed/" + path: bad}).get, "second", SECONDARY)
    print("host check: fresh readiness and independent session evidence only (no VM run)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", nargs="?", type=Path, help="LoricaOS development desktop ISO")
    parser.add_argument("--code", type=Path, default="/usr/share/OVMF/OVMF_CODE_4M.fd")
    parser.add_argument("--vars", type=Path, default="/usr/share/OVMF/OVMF_VARS_4M.fd")
    parser.add_argument("--captures", type=Path, help="retain serial logs and screenshots")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--host-check", action="store_true", help="test evidence without QEMU")
    modes.add_argument("--live-turnover", action="store_true", help="diskless live sign-outs and greeter restart")
    modes.add_argument("--jobs", action="store_true", help="exercise both installed PTY surfaces for each user")
    parser.add_argument("--scopes", action="store_true", help="leave armed jobs at both installed sign-outs")
    options = parser.parse_args()
    if options.scopes and not options.jobs:
        parser.error("--scopes requires --jobs and matching login-scope media")
    if options.host_check:
        if options.iso:
            parser.error("--host-check does not boot an ISO")
        host_check()
    elif not options.iso or not options.iso.is_file():
        parser.error("provide a desktop ISO or use --host-check")
    else:
        print("development desktop SHA-256:", installer["digest"](options.iso).hex(), flush=True)
        if options.captures:
            options.captures.mkdir(parents=True, exist_ok=True)
        if options.live_turnover:
            live_turnover(options.iso, options.captures)
        else:
            with installed_primary(options.iso, options.code, options.vars, desktop=True,
                                   captures=options.captures) as (work, args):
                args.jobs = options.jobs
                args.scopes = options.scopes
                run(work, args)
            print("PASS: installed Bastion river → reed → river in one UEFI boot")
