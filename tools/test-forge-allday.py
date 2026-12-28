#!/usr/bin/env python3
"""One hour of mixed Forge use on disposable Lantern QA media.

Build ports/lantern/shell first, as for ports/lantern/qa/run.py. The same
QEMU and writable root survive a guest restart. Only the QA disk in the new output directory is writable guest media.
Uses the same BIOS boot as the existing Lantern tests.
"""
import argparse
import json
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import sys
import tempfile
import time

from catalog_guest import file_bytes
from job_control import wait_pid
from qemu_guest import machine

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS.parent / "ports/lantern/qa"))
import fixture
import run as lantern
import soak

draft = runpy.run_path(str(TOOLS / "test-draft-recovery.py"))
observe = runpy.run_path(str(TOOLS / "test-power.py"))["observe"]
FATAL = runpy.run_path(str(TOOLS / "test-soak.py"))["FATAL"]
HOME = "/home/live"
RESTORE = HOME + "/rebootproof"
HOUR = 3600


def command(args, work):
    # Same restricted guestfwd and fixture CA as the standalone Lantern soak.
    # No snapshot=on: the new disk must survive reset and be examined offline.
    nic = ("user,model=e1000,ipv6=off,restrict=on,"
           f"guestfwd=tcp:10.0.2.100:443-cmd:python3 -B fixture.py {args.credentials}")
    return ["qemu-system-x86_64", "-machine", "q35", "-accel", "tcg", "-cpu", "max",
            "-smp", "2", "-m", "3072", "-vga", "std", "-nic", nic,
            "-object", "rng-random,id=rng0,filename=/dev/urandom",
            "-device", "virtio-rng-pci,rng=rng0",
            "-boot", "order=d", "-cdrom", "guest.iso",
            "-drive", "file=disk.img,if=none,id=root,format=raw",
            "-device", "virtio-blk-pci,drive=root"]


class Trace(soak.Trace):
    def line(self, line):
        super().line(line)
        if "[LANTERN-QA] sample " in line:
            stamp = re.search(r"\[guest-ms=(\d+)\]", line)
            if not stamp:
                raise RuntimeError("Missing guest clock: " + line)
            now = int(stamp[1])
            self.samples[-1]["guest_ms"] = now
            if len(self.samples) > 1 and not 0 < now - self.samples[-2]["guest_ms"] <= 10000:
                raise RuntimeError("Interrupted guest samples: " + line)


def shot(browser, name):
    time.sleep(.6)
    image = browser.screen()
    image.save(browser.work / (name + ".png"))
    return image.tobytes()


def folder(vm, name):
    draft["launch"](vm, "files", "FILES")
    vm.keys("ctrl-n", ":" + name, "ret")
    vm.expect(f"[FILES] op=mkdir path={HOME}/{name}", 10)
    vm.keys("ret")


def cycle(browser, number, lock):
    vm = browser.vm
    browser.navigate("cross-site", fixture.FORM, (400, 248))
    browser.type_form()
    browser.navigate("back", fixture.HOME, (345, 184))

    name = f"day{number}"
    path = f"{HOME}/{name}"
    payload = f"lorica{number}"
    folder(vm, name)
    vm.keys("ctrl-e", ":note", "ret")
    vm.expect(f"[FILES] op=create path={path}/note", 10)
    vm.expect("[EDIT] connected", 15)
    time.sleep(.6)
    vm.keys(":" + payload, "ctrl-s")
    vm.expect(f"[EDIT] saved {path}/note (1 lines)", 10)
    shot(browser, name + "-saved")
    draft["close"](vm, "EDIT")
    browser.poll()

    vm.keys("ctrl-t")
    vm.expect("[TERM] cwd=" + path, 12)
    vm.expect("[TERM] connected", 10)
    time.sleep(.7)
    vm.offset = vm.line(f"printf {payload} > check && diff note check && exit")
    vm.expect("[TERM] exit", 12)
    time.sleep(.6)
    if lock:
        vm.keys("ctrl-alt-l")
        vm.expect("[BASTION] lock ready", 12)
        shot(browser, "locked")
        vm.keys(":live", "ret")
        vm.expect("[LUMEN] session resumed", 12)
        shot(browser, "resumed")
        browser.results["lock_cycle"] = number
    vm.keys("alt-w")
    vm.expect("[FILES] exit", 10)
    browser.visual("foreground", lambda im: soak.page(im, fixture.HOME))
    return path + "/note", payload


def workload(browser, smoke):
    results = browser.results
    browser.trace = Trace(results)
    browser.wait(lambda: browser.trace.samples, "broker baseline", 120)
    browser.navigate("launch", fixture.HOME)
    soak.verify_network(browser.log)
    start = time.monotonic()
    first = browser.trace.samples[-1]
    browser.trace.warm = first["free_kib"]
    # Back-to-back cycles, no skipped slots or partial final iteration.
    # Both clocks must cover the hour, excluding startup and teardown.
    while True:
        n = len(results["cycles"]) + 1
        record = dict(number=n, start_s=round(time.monotonic() - start, 3), complete=False)
        results["cycles"].append(record)
        print(f"Cycle {n} at {record['start_s']}s", flush=True)
        lock = "lock_cycle" not in results and (smoke or time.monotonic() - start >= HOUR / 2)
        path, payload = cycle(browser, n, lock)
        seq = len(browser.trace.samples)
        browser.wait(lambda: len(browser.trace.samples) > seq, "cycle completion sample")
        last = browser.trace.samples[-1]
        elapsed = time.monotonic() - start
        guest_ms = last["guest_ms"] - first["guest_ms"]
        record.update(path=path, expected=payload, end_s=round(elapsed, 3),
                      guest_ms=guest_ms, sample=last["sequence"], complete=True)
        results.update(elapsed_s=record["end_s"], guest_elapsed_ms=guest_ms)
        save(browser.work, results)
        if smoke or (n >= 2 and elapsed >= HOUR and guest_ms >= HOUR * 1000 and "lock_cycle" in results):
            break
    soak.verify_network(browser.log)
    browser.close()
    try:
        browser.finish()
    except RuntimeError as error:
        # Still exercise draft recovery and restart after a long run.
        # The recorded resource failures make the overall test fail later.
        if str(error) != "Memory, web process or scroll checks failed. See results.json":
            raise
        results["resource_error"] = str(error)


def crash_editor(browser):
    # Editor handles SIGTERM. Instead interrupt the real foreground PTY job
    # with SIGINT. Its stderr goes to a file, checked after shutdown.
    vm = browser.vm
    draft["launch"](vm, "terminal", "TERM")
    vm.keys("alt-1")
    time.sleep(.6)
    start = vm.line("/apps/editor/editor 2>/home/live/crashlog")
    editor = re.compile(rb"\[PROC\] exec pid=(\d+) ppid=\d+ /apps/editor/editor\r?\n")
    pid = wait_pid(vm, start, lambda data: next(iter(editor.findall(data)), None),
                   phase="foreground Editor", timeout=15).decode()
    time.sleep(1)
    vm.keys("alt-2", "ctrl-n", ":re", "ctrl-d", ":covered")
    time.sleep(6)  # idle checkpoint after Keep Draft
    pixels = shot(browser, "dirty")
    for right in (640, 1280):
        browser.ui.check_close(pixels, right, 34)
    browser.ui.click(310, 50)
    vm.offset = vm.log.stat().st_size
    vm.keys("ctrl-c")
    vm.expect(f"[SIGNAL] pid={pid} /apps/editor/editor killed by signal 2\r\n", 12)
    vm.expect(f"[PROC] exit pid={pid} ", 10)
    browser.results["editor_crash"] = dict(pid=int(pid), signal=2)
    time.sleep(.6)
    vm.line("grep checkpoint /home/live/crashlog && exit")
    vm.expect("[TERM] exit", 10)
    time.sleep(.6)


def power_action(browser, power, action):
    vm = browser.vm
    if action == "shutdown":
        # BIOS can emit a second guest reset while rebooting. Drain only that
        # already completed restart's event before arming the shutdown check.
        receive = power.receive
        extra = []

        def drain(deadline):
            while True:
                message = receive(deadline)
                data = message.get("data", {})
                if (message.get("event") == "RESET" and data.get("guest") is True
                        and data.get("reason") == "guest-reset" and not extra
                        and browser.results.get("restart") and browser.results.get("restored")):
                    extra.append(message)
                    print("QMP: additional RESET from previous restart", flush=True)
                    continue
                return message

        power.receive = drain
        try:
            power.arm()
        finally:
            del power.receive
        browser.results["additional_restart_resets"] = len(extra)
    else:
        power.arm()
    vm.offset = vm.log.stat().st_size
    browser.ui.click(30, 17)
    browser.ui.click(100, 334 if action == "restart" else 366)
    vm.expect("[LUMEN] confirm " + action, 10)
    vm.keys("tab", "ret")
    if action == "restart":
        vm.expect("[PROJECTS] saved slot=8 windows=1", 12)
    vm.expect("[LUMEN] dispatch " + action, 10)
    vm.expect("[POWER] all children reaped", 30)
    vm.expect(f"[POWER] synced; requesting {action} attempt=1", 10)
    vm.expect("[AEGIS] " + ("Rebooting..." if action == "restart" else "System halted."), 15)
    power.expect(action)
    browser.results[action] = True


def restart_and_recover(browser, power):
    vm = browser.vm
    folder(vm, "rebootproof")
    vm.keys("alt-1")
    browser.ui.check_close(shot(browser, "before-restart"), 640, 34)
    vm.keys("alt-b", "down", "ret")
    vm.expect("[PROJECTS] automatic=1", 10)
    power_action(browser, power, "restart")
    boot = vm.offset
    vm.expect("[BASTION] autologin OK", 120)
    for marker in ("[DOCK] ready", "[FILES] connected", "cwd=" + RESTORE,
                   "desk=0 frame=0,34 640x670"):
        vm.offset = boot
        vm.expect(marker, 25)
    browser.ui.check_close(shot(browser, "restored"), 640, 34)
    vm.offset = vm.log.stat().st_size
    vm.keys("ctrl-n", ":after", "ret")
    vm.expect("[FILES] op=mkdir path=" + RESTORE + "/after", 10)
    if vm.log.read_bytes()[boot:].count(b"[PROJECTS] restored gid=") != 1:
        raise RuntimeError("Expected exactly one restored window")
    browser.results["restored"] = RESTORE

    # A killed owner can retain a draft claim in volatile /tmp until reset.
    draft["launch"](vm, "editor", "EDIT", offer=True)
    shot(browser, "offer")
    vm.keys("left", "ret")
    vm.expect("[EDIT] restored unsaved", 10)
    shot(browser, "recovered")
    vm.keys("ctrl-s", "ctrl-u")
    vm.line("copy.txt")
    vm.expect("[EDIT] saved /home/live/copy.txt", 10)
    draft["close"](vm, "EDIT")
    power_action(browser, power, "shutdown")


def fsck(work, results):
    with (work / "fsck.log").open("wb") as log:
        check = subprocess.run(["e2fsck", "-fn", work / "disk.img"], stdout=log, stderr=subprocess.STDOUT)
    results["fsck_exit"] = check.returncode
    check.check_returncode()


def offline(work, results):
    disk = work / "disk.img"
    crash = file_bytes(disk, "home/live/crashlog") or b""
    if (b"[EDIT] draft kept" not in crash or b"[EDIT] recovery checkpoint tab=2 bytes=9" not in crash
            or b"[EDIT] exit" in crash):
        raise RuntimeError(f"Missing dirty Editor checkpoint or cooperative exit: {crash[-500:]!r}")
    expected = {c["path"]: c["expected"] for c in results["cycles"]}
    expected[HOME + "/copy.txt"] = "recovered"
    for path, payload in expected.items():
        if file_bytes(disk, path.lstrip("/")) != payload.encode():
            raise RuntimeError("Wrong saved bytes: " + path)
    results["verified_files"] = expected


def save(work, results):
    tmp = work / "results.tmp"
    tmp.write_text(json.dumps(results, indent=2) + "\n")
    tmp.replace(work / "results.json")


def exercise(args, work, results):
    with (work / "qemu.log").open("w") as log, machine(
            work, "vm", command(args, work), stderr=log, power=True) as (vm, _):
        browser = soak.Soak(vm, work, results)
        try:
            workload(browser, args.smoke)
            crash_editor(browser)
            with observe(work) as power:
                restart_and_recover(browser, power)
        except BaseException:
            try:
                browser.screen().save(work / "failure.png")
            except Exception as error:
                results["capture_error"] = str(error)
            raise
    data = vm.log.read_bytes()
    if any(marker in data for marker in FATAL) or any(data.count(marker) != 2 for marker in
            (b"[BASTION] autologin OK", b"[LUMEN] ready", b"[DOCK] ready", b"[SHELL] ready")):
        raise RuntimeError("Guest failure or unexpected desktop replacement")
    if data.count(b"[LANTERN-QA] Aegis masked spawn") != 1:
        raise RuntimeError("Expected one continuous Lantern instance")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("build", "cc", "kernel", "runtime", "view", "output"):
        cli.add_argument("--" + name, type=Path, required=True)
    cli.add_argument("--code", type=Path, default="/usr/share/OVMF/OVMF_CODE_4M.fd")
    cli.add_argument("--vars", type=Path, default="/usr/share/OVMF/OVMF_VARS_4M.fd")
    cli.add_argument("--smoke", action="store_true", help="one cycle, including crash and restart")
    cli.set_defaults(mode="browser", soak=True, allday=True, site=None, url=None, fault_recovery=False)
    args = cli.parse_args()
    work = args.output.resolve()
    work.mkdir(parents=True)
    results = dict(passed=False, smoke=args.smoke, minimum_seconds=0 if args.smoke else HOUR,
                   cycles=[], navigations=[], samples=[], budget_kib=soak.BUDGET,
                   over_budget=[], process_failures=[], scroll_failures=[])
    try:
        with tempfile.TemporaryDirectory(dir="/tmp") as keys:
            args.credentials = Path(keys)
            fixture.prepare(args.credentials)
            lantern.media(args, work)
            try:
                exercise(args, work, results)
            except BaseException:
                # machine() has reaped QEMU. Preserve the original guest
                # failure if its interrupted disk also fails the check.
                try:
                    fsck(work, results)
                except Exception as error:
                    results["fsck_error"] = str(error)
                raise
            fsck(work, results)
            offline(work, results)
        if results.get("resource_error"):
            raise RuntimeError(results["resource_error"])
        results["passed"] = True
    except BaseException as error:
        results["error"] = f"{type(error).__name__}: {error}"
        raise
    finally:
        save(work, results)
    print(f"PASS: {len(results['cycles'])} mixed cycles, crash recovery and restart. {work}")


if __name__ == "__main__":
    main()
