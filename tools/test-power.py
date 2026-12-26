#!/usr/bin/env python3
"""Guest-initiated restart and S5 on a new, disposable UEFI installation.

Only a QMP guest event after ordered Vigil evidence counts. A host quit,
QMP EOF or the same boot reaching another login prompt cannot pass.
"""
import argparse
import contextlib
import json
from pathlib import Path
import re
import runpy
import shutil
import socket
import tempfile
import time

from catalog_guest import esp_bytes, file_bytes
from job_control import interrupt
from qemu_guest import qemu
from session_accounts import PASSWORDS, PRIMARY, installed_primary, installer


Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]
login = runpy.run_path(str(Path(__file__).with_name("test-desktop-accounts.py")))
MOUNT = b"[EXT2] OK: mounted vblk0p1"
SERVICE = rb"\[POWER\] (TERM|KILL|reaped) ([a-z0-9-]+) pid=(\d+)(?: status=(\d+))?\r?\n"


def transition(message):
    event = message.get("event")
    if event not in ("SHUTDOWN", "RESET"):
        return None
    data = message.get("data", {})
    if data.get("guest") is not True:
        raise RuntimeError(f"host event is not guest power: {message}")
    reason = data.get("reason")
    if event == "RESET" and reason == "guest-reset":
        return "restart"
    if event == "SHUTDOWN" and reason == "guest-shutdown":
        return "shutdown"
    raise RuntimeError(f"unexpected QMP event: {message}")


class Power:
    def __init__(self, sock):
        self.sock = sock
        self.pending = b""

    def receive(self, deadline):
        while b"\n" not in self.pending:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("QMP power deadline expired")
            self.sock.settimeout(remaining)
            chunk = self.sock.recv(8192)
            if not chunk:
                raise RuntimeError("QMP disconnected before power evidence")
            self.pending += chunk
        line, self.pending = self.pending.split(b"\n", 1)
        return json.loads(line)

    def command(self, name):
        deadline = time.monotonic() + 5
        self.sock.sendall(json.dumps({"execute": name}).encode() + b"\r\n")
        while True:
            reply = self.receive(deadline)
            if "return" in reply:
                return reply["return"]
            if "error" in reply or transition(reply):
                raise RuntimeError(f"unexpected response to {name}: {reply}")

    def arm(self):
        # The reply fences off events buffered before the action.
        if not self.command("query-status")["running"]:
            raise RuntimeError("guest not running before power request")

    def expect(self, action):
        deadline = time.monotonic() + 20
        while True:
            event = self.receive(deadline)
            actual = transition(event)
            if actual is None:
                continue
            if actual != action:
                raise RuntimeError(f"expected {action}, got {actual}")
            print(f"QMP: {event['event']} {event['data']['reason']}", flush=True)
            return


@contextlib.contextmanager
def observe(work):
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(5)
        with contextlib.chdir(work):
            sock.connect("power")
        control = Power(sock)
        if "QMP" not in control.receive(time.monotonic() + 5):
            raise RuntimeError("missing QMP greeting")
        control.command("qmp_capabilities")
        yield control


def evidence(log, action, desktop=False):
    session = b"bastion" if desktop else b"getty"
    target = action.encode()
    final = b"[AEGIS] Rebooting..." if action == "restart" else b"[AEGIS] System halted."
    markers = (b"[POWER] begin " + target, b"[VIGIL] " + session + b" scope drained generation=",
               b"[POWER] all children reaped", b"[POWER] synced; requesting " + target + b" attempt=1",
               final)
    positions = [log.find(m) for m in markers]
    if (any(log.count(m) != 1 for m in markers) or positions != sorted(positions)
            or log.count(b"[POWER] begin ") != 1 or log.count(b"[POWER] synced;") != 1
            or any(m in log for m in (b"PANIC", b"[VIGIL-ERROR]", b"withheld", b" failed errno="))):
        raise RuntimeError(f"{action}: missing, failed or unordered power transition")
    requested = {}
    reaped = set()
    for hit in re.finditer(SERVICE, log):
        op, name, pid, status = hit.groups()
        if not positions[0] < hit.start() < positions[2] or int(pid) <= 1:
            raise RuntimeError("invalid service shutdown boundary")
        if op == b"TERM":
            if name in requested or pid in requested.values():
                raise RuntimeError("repeated stop or shared service PID")
            requested[name] = pid
        elif requested.get(name) != pid or name in reaped:
            raise RuntimeError("unexpected escalation or wait")
        elif op == b"reaped":
            if not status or (name == session and hit.start() > positions[1]):
                raise RuntimeError("invalid service wait")
            reaped.add(name)
    required = {session, b"chronos", b"dhcp", b"sshd"}
    if desktop:
        required.update((b"lumen-shell", b"citadel-dock"))
    if not required <= reaped or requested.keys() != reaped:
        raise RuntimeError(f"incomplete service waits: {requested} vs {reaped}")
    if not re.search(rb"\[SIGNAL\] pid=\d+ /bin/sleep killed by signal (15|9)\r?\n",
                     log[positions[0]:positions[1]]):
        raise RuntimeError("missing armed job cancellation before scope drain")
    if desktop:
        marker = b"[LUMEN] dispatch " + target
        if log.count(b"[LUMEN] dispatch ") != 1 or not 0 <= log.find(marker) < positions[0]:
            raise RuntimeError("missing or duplicated compositor dispatch")


def console(vm, control, action, first, witness):
    vm.expect(f"\n{PRIMARY}@loricaos:~", 20)
    if first:
        vm.line("echo preserved > power.txt && echo saved")
        vm.expect("\nsaved\r", 8)
    else:
        vm.line("cat power.txt")
        vm.expect("\npreserved\r", 8)
    vm.expect(f"\n{PRIMARY}@loricaos:~", 8)
    vm.line(f"stsh -c 'echo armed > {witness} && sleep 20 && echo late > late' &")
    vm.line(f"cat {witness}")
    vm.expect("\narmed\r", 8)
    vm.expect(f"\n{PRIMARY}@loricaos:~", 8)
    control.arm()
    return vm.line("reboot" if action == "restart" else "shutdown")


def desktop(vm, control, args, action, first, witness):
    ui = Desktop(vm, args.captures)
    time.sleep(.7)
    vm.keys("esc")

    def menu():
        vm.offset = vm.log.stat().st_size
        ui.click(30, 17)
        ui.click(100, 334 if action == "restart" else 366)

    def open_app(query, tag):
        vm.offset = vm.log.stat().st_size
        vm.keys("alt-spc", ":" + query, "ret")
        vm.expect(f"[{tag}] connected", 12)
        time.sleep(.6)

    if first:
        open_app("editor", "EDIT")
        vm.keys(":preserved")
        open_app("calendar", "CAL")
        vm.keys(":appointment")
        for tag, review in (("CAL", "review"), ("EDIT", "unsaved changes")):
            menu()
            vm.expect("[LUMEN] review unsaved document", 8)
            vm.expect(f"[{tag}] {review}", 8)
            vm.keys("ret")
            vm.expect(f"[{tag}] cancelled", 8)
            vm.keys("ctrl-s")
            vm.expect(f"[{tag}] saved ", 8)
            vm.keys("esc")
            vm.expect(f"[{tag}] exit", 8)
            vm.expect("[LUMEN] reaped pid=", 8)
            time.sleep(.5)
    menu()
    vm.expect(f"[LUMEN] confirm {action}", 8)
    installer["capture"](vm, args, witness + "-cancel")
    vm.keys("ret")  # the default action must not dispatch
    vm.expect(f"[LUMEN] cancelled {action}", 8)
    control.arm()
    vm.keys("ctrl-alt-t")
    time.sleep(.9)
    if not first:
        interrupt(vm, "reopened document", "test $(cat untitled.txt) = preserved && sleep 30")
    vm.line(f"stsh -c 'echo armed > {witness} && sleep 30 && echo late > late' &")
    interrupt(vm, "armed", f"test $(cat {witness}) = armed && sleep 30")
    vm.keys("ctrl-alt-t")
    open_app("settings", "SETTINGS")
    vm.keys("ctrl-f", ":power", "ret")
    vm.expect("[SETTINGS] page=Power", 8)
    vm.keys(*(["right"] * (3 if action == "restart" else 4)), "ret")
    vm.expect(f"[LUMEN] confirm {action}", 8)
    installer["capture"](vm, args, witness + "-confirm")
    control.arm()
    start = vm.log.stat().st_size
    vm.keys("tab", "ret")
    return start


def second_boot(log):
    if (log.count(MOUNT) != 1 or not re.search(rb"\[PROF\] \d+ ms vigil-enter\r?\n", log)
            or b"not cleanly unmounted" in log or b"PANIC" in log):
        raise RuntimeError("missing or unhealthy fresh installed boot")


def retry(options):
    """Only the deliberately relinked live ISO should reach the retry prompt."""
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        try:
            with qemu(work, "retry", ["-cdrom", str(options.iso.resolve()), "-boot", "order=d"],
                      power=True) as vm, observe(work) as power:
                vm.expect("[BASTION] autologin OK", 60)
                login["ready"](vm, vm.offset)
                time.sleep(.7)
                vm.keys("esc")
                ui = Desktop(vm, options.captures)
                for attempt in (1, 2):
                    ui.click(30, 17)
                    ui.click(100, 366)
                    vm.expect("[LUMEN] confirm shutdown", 8)
                    power.arm()
                    vm.keys("tab", "ret")
                    vm.expect("[LUMEN] dispatch shutdown", 8)
                    if attempt == 1:
                        vm.expect("[POWER-PROBE] first signal refused", 8)
                        vm.expect("[LUMEN-ERROR] Power: Request failed. Dismiss and try again.", 8)
                        installer["capture"](vm, options, "dispatch-error")
                        power.arm()
                        vm.keys("esc")
                    else:
                        vm.expect("[POWER-PROBE] retry", 8)
                        power.expect("shutdown")
                log = vm.log.read_bytes()
                if (log.count(b"[LUMEN] dispatch ") != 2 or log.count(b"[POWER] begin ") != 1
                        or log.count(b"[POWER] synced; requesting shutdown attempt=1") != 1
                        or log.find(b"[POWER] begin shutdown") < log.index(b"[POWER-PROBE] retry")
                        or b"[AEGIS] System halted." not in log or b"PANIC" in log):
                    raise RuntimeError("unexpected power request sequence")
                print("PASS: failed signal, visible retry, one guest shutdown")
        finally:
            if options.captures and (work / "retry.log").exists():
                shutil.copyfile(work / "retry.log", options.captures / "retry.log")


def sign_in(vm, args):
    boot = vm.offset
    if args.desktop:
        vm.expect("[BASTION] greeter ready", 90)
        vm.keys(":" + PRIMARY, "tab", ":" + PASSWORDS[PRIMARY])
        start = vm.log.stat().st_size
        vm.keys("ret")
        login["ready"](vm, start)
        if b"autologin OK" in vm.log.read_bytes()[boot:vm.offset]:
            raise RuntimeError("expected manual sign-in")
    else:
        installer["sign_in"](vm, args, "vblk0", PASSWORDS[PRIMARY])
    second_boot(vm.log.read_bytes()[boot:vm.offset])


def cold_reopen(work, args):
    # Start a new QEMU process on a copy, keeping the actual S5 disk and
    # its two-boot log intact. Host quit here is teardown, not evidence.
    cold = work / "cold"
    cold.mkdir()
    for name in ("disk.raw", "code.fd", "vars.fd"):
        shutil.copyfile(work / name, cold / name)
    try:
        with installer["boot"](cold, args, False) as vm:
            sign_in(vm, args)
            if args.desktop:
                time.sleep(.7)
                vm.keys("esc", "ctrl-alt-t")
                time.sleep(.9)
                interrupt(vm, "cold reopen", "test $(cat untitled.txt) = preserved && sleep 30")
            else:
                vm.expect(f"\n{PRIMARY}@loricaos:~", 20)
                vm.line("cat power.txt")
                vm.expect("\npreserved\r", 8)
                vm.expect(f"\n{PRIMARY}@loricaos:~", 8)
    finally:
        if (cold / "installed.log").exists():
            (cold / "installed.log").rename(work / "cold.log")
    log = (work / "cold.log").read_bytes()
    if log.count(MOUNT) != 1 or any(m in log for m in (b"PANIC", b"[VIGIL-ERROR]", b"[POWER] begin")):
        raise RuntimeError("unexpected cold boot after S5")


def check_boot_count(log, restarts):
    if (log.count(MOUNT) != restarts + 1 or log.count(b"[AEGIS] Rebooting...") != restarts
            or log.count(b"[AEGIS] System halted.") != 1
            or log.count(b"[POWER] begin ") != restarts + 1
            or any(m in log for m in (b"PANIC", b"Login incorrect", b"[VIGIL-ERROR]",
                                      b"not cleanly unmounted"))):
        raise RuntimeError("incorrect number of installed boots or guest error")


def run(work, args, restarts):
    esp = esp_bytes(work / "disk.raw")
    witnesses = []
    with installer["boot"](work, args, False, power=True) as vm, observe(work) as power:
        for i in range(restarts + 1):
            action = "restart" if i < restarts else "shutdown"
            # Require new evidence even when the same disk reboots many times.
            witness = f"restart{i+1}" if i and action == "restart" else action
            witnesses.append(witness)
            boot = vm.offset
            sign_in(vm, args)
            start = (desktop(vm, power, args, action, i == 0, witness) if args.desktop else
                     console(vm, power, action, i == 0, witness))
            power.expect(action)
            log = vm.log.read_bytes()
            evidence(log[start:], action, args.desktop)
            if args.desktop:
                prior = log[boot:start]
                if (prior.count(f"[LUMEN] confirm {action}".encode()) != 2
                        or prior.count(f"[LUMEN] cancelled {action}".encode()) != 1
                        or prior.count(b"[LUMEN] review unsaved document") != (2 if i == 0 else 0)
                        or any(m in prior for m in (b"[SETTINGS] confirmation", b"[LUMEN] dispatch ",
                                                     b"[POWER] begin", b"autologin OK"))):
                    raise RuntimeError("unexpected confirmation, review or early dispatch")
            if action == "restart":
                # A guest can already be printing the next boot before
                # QMP is read. Rewind only to the end of this kernel.
                vm.offset = log.index(b"[AEGIS] Rebooting...", start) + len(b"[AEGIS] Rebooting...")
            elif power.command("query-status")["status"] != "shutdown":
                raise RuntimeError("guest did not remain stopped after S5")
    log = vm.log.read_bytes()
    check_boot_count(log, restarts)
    image = installer["check_disk"](work, work / "disk.raw", 512, False, args.desktop)
    if esp_bytes(work / "disk.raw") != esp:
        raise RuntimeError("installed EFI partition changed")
    document = ("untitled.txt", b"preserved") if args.desktop else ("power.txt", b"preserved\n")
    if args.desktop:
        calendar = file_bytes(image, f"home/{PRIMARY}/.calendar") or b""
        if not re.fullmatch(rb"\d{4}-\d\d-\d\d appointment\n", calendar):
            raise RuntimeError("Calendar did not retain the reviewed note")
    for name, expected in [document, ("late", None), *((w, b"armed\n") for w in witnesses)]:
        if file_bytes(image, f"home/{PRIMARY}/{name}") != expected:
            raise RuntimeError(f"unexpected disk evidence: {name}")
    boots = []
    for name in ("vigil.previous.log", "vigil.log"):
        data = file_bytes(image, "var/log/" + name) or b""
        ids = set(re.findall(rb"^boot=([a-f0-9]{32}) ", data, re.M))
        if (len(ids) != 1 or data.count(b"end=prepared") != 1 or b"end=failed" in data
                or b"ended uncleanly" in data):
            raise RuntimeError(f"missing or incomplete shutdown log {name}")
        boots.append(ids.pop())
    if boots[0] == boots[1]:
        raise RuntimeError("stale boot ID")
    cold_reopen(work, args)
    print(f"PASS: {restarts} guest resets, fresh sign-ins, S5, stopped-disk bytes and cold sign-in after S5")


def host_check():
    from unittest import TestCase
    test = TestCase()
    for event, reason, action in (("RESET", "guest-reset", "restart"),
                                  ("SHUTDOWN", "guest-shutdown", "shutdown")):
        message = {"event": event, "data": {"guest": True, "reason": reason}}
        test.assertEqual(transition(message), action)
        for bad in ({"guest": False, "reason": "host-qmp-quit"}, {"guest": True, "reason": "guest-panic"}):
            with test.assertRaises(RuntimeError):
                transition({"event": event, "data": bad})
    a, b = socket.socketpair()
    with a, b:
        control = Power(a)
        with test.assertRaises(TimeoutError):
            control.receive(time.monotonic())
        b.close()
        with test.assertRaisesRegex(RuntimeError, "disconnected"):
            control.expect("shutdown")
    log = b"[POWER] begin restart\n"
    for i, name in enumerate(("getty", "chronos", "dhcp", "sshd"), 2):
        log += f"[POWER] TERM {name} pid={i}\n[POWER] reaped {name} pid={i} status=15\n".encode()
    log += (b"[SIGNAL] pid=15 /bin/sleep killed by signal 15\n"
            b"[VIGIL] getty scope drained generation=1\n[POWER] all children reaped\n"
            b"[POWER] synced; requesting restart attempt=1\n[AEGIS] Rebooting...\n")
    evidence(log, "restart")
    for bad in (log.replace(b"reaped getty", b"missed getty"), log.replace(b"pid=5", b"pid=2"),
                log.replace(b"drained", b"stalled"), log + b"PANIC", log + b"[POWER] begin restart",
                log.replace(b"signal 15", b"signal 2"),
                log.replace(b"synced;", b"failed errno=5")):
        with test.assertRaises(RuntimeError):
            evidence(bad, "restart")
    with test.assertRaises(RuntimeError):
        second_boot(b"login: ")
    boots = (MOUNT + b"\n" + log) * 20 + MOUNT + b"\n[POWER] begin shutdown\n[AEGIS] System halted."
    check_boot_count(boots, 20)
    for bad in (boots + MOUNT, boots.replace(b"Rebooting...", b"timeout", 1),
                boots.replace(b"System halted.", b"host quit"), boots + b"not cleanly unmounted"):
        with test.assertRaises(RuntimeError):
            check_boot_count(bad, 20)
    print("host check: rejected stale boot, incomplete waits, timeout, disconnect and host power")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("iso", nargs="?", type=Path)
    cli.add_argument("--code", type=Path, default="/usr/share/OVMF/OVMF_CODE_4M.fd")
    cli.add_argument("--vars", type=Path, default="/usr/share/OVMF/OVMF_VARS_4M.fd")
    cli.add_argument("--captures", type=Path)
    cli.add_argument("--restarts", type=int, default=1, help="guest resets on the same disk before S5")
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument("--desktop", action="store_true")
    mode.add_argument("--retry-probe", action="store_true", help="diskless test-only Lumen --wrap=kill ISO")
    cli.add_argument("--host-check", action="store_true")
    options = cli.parse_args()
    if options.restarts < 1 or (options.retry_probe and options.restarts != 1):
        cli.error("use a positive restart count with an installed profile")
    if options.host_check and not options.iso:
        return host_check()
    if options.host_check or not options.iso:
        cli.error("provide an ISO or --host-check")
    if options.captures:
        options.captures.mkdir(parents=True, exist_ok=True)
    if options.retry_probe:
        return retry(options)
    with installed_primary(options.iso, options.code, options.vars, desktop=options.desktop,
                           captures=options.captures) as (work, args):
        run(work, args, options.restarts)


if __name__ == "__main__":
    main()
