#!/usr/bin/env python3
"""Exercise the x86 desktop against QEMU's isolated DHCP and a local HTTP fixture.

No host port, disks, external network, DNS or raw frames. guestfwd starts one
stdio helper per HTTP connection inside a fresh temp dir. UI timings include
the keyboard action; HTTP timings run from the GET request to byte verification.
"""
import argparse
import contextlib
import hashlib
from pathlib import Path
import shutil
import sys
import tempfile
import time

from network_fixture import SIZE
from qemu_guest import qemu


MODELS = {"virtio-net-pci": "virtio-net", "e1000": "e1000",
          "rtl8139": "rtl8139", "vmxnet3": "vmxnet3"}
LEASE = "[DHCP] acquired 10.0.2.15/24 gw 0.0.0.0"
DHCP_DOWN = "[DHCP] link down"
DHCP_UP = "[DHCP] link up"
WITHDRAWN = "[NET] configured: 0.0.0.0/0 gw 0.0.0.0"
LOCAL = "[NETMAN] No gateway"
ABSENT = "[NETMAN] No interface"
DOWN = "[NETMAN] Link down"
NO_ADDRESS = "[NETMAN] No IPv4 address"


def link(vm, up):
    response = vm.command("set_link card " + ("on" if up else "off"))
    if b"Error" in response or b"not found" in response:
        raise RuntimeError(f"QEMU link change failed: {response!r}")


def check_guest(vm):
    log = vm.log.read_bytes()
    for problem in (b"PANIC", b"ARP resolve timeout for 0.0.0.0", b"[TERM] pty failed"):
        if problem in log:
            raise RuntimeError(problem.decode())
    return log


def transfer(vm, work, number, events, note):
    # One conditional job per attempt, never retry. Require a fresh pair of
    # connections, numbered URLs, guest file and exact, attempt-specific bytes.
    (work / "attempt").write_text(str(number))
    note(f"transfer {number}: typing GET + PUT")
    # Keep the job on one 100-column terminal line so redraws don't obscure
    # curl's result in the capture. -q disables curl startup configuration.
    url = f"10.0.2.100/{number}"
    vm.line(f"curl -q -m15 -o t{number} {url} && curl -q -m15 --upload-file t{number} {url}")
    until = time.monotonic() + 42
    times = {}
    for stage in ("started", "GET", "sent", "started", "PUT", "verified"):
        while not (line := events.readline()):
            check_guest(vm)
            if time.monotonic() >= until:
                raise RuntimeError(f"transfer {number}: timed out waiting for {stage} "
                                   f"after {', '.join(times) or 'no fixture activity'}")
            time.sleep(.05)
        stamp, event = line.rstrip().split(" ", 1)
        if event != f"{number} {stage}":
            elapsed = float(stamp) - times.get("started", float(stamp))
            raise RuntimeError(f"transfer {number}: expected {stage}, got {event} "
                               f"({elapsed:.3f}s since helper start)")
        times[stage] = float(stamp)
    # Both endpoints of this interval come from the stdio helper, not keyboard
    # entry time, screenshot delays or the driver's polling interval.
    note(f"transfer {number}: {SIZE} bytes verified; "
         f"GET to PUT={times['PUT']-times['GET']:.3f}s "
         f"GET to verified={times['verified']-times['GET']:.3f}s")


def drive(vm, args, work, model, note):
    def shot(name):
        time.sleep(.55)
        vm.command(f"screendump {name}.ppm")
        if not (work / f"{name}.ppm").stat().st_size:
            raise RuntimeError(f"Empty capture: {name}")

    def observe(action, *markers, timeout=15, phase=None):
        # DHCP and the desktop race at boot. Netman can also print its state
        # *before* "connected". Observe each independently in this action's
        # serial window, never by rewinding into an earlier launch or cycle.
        # A tuple denotes alternative spellings of a single required state.
        pending = [(m,) if isinstance(m, str) else m for m in markers]
        prefix = f"{phase}: " if phase else ""
        offset = vm.log.stat().st_size
        start = time.monotonic()
        action()
        while True:
            output = check_guest(vm)[offset:]
            elapsed = time.monotonic() - start
            for choices in pending.copy():
                marker = next((m for m in choices if m.encode() in output), None)
                if marker is not None:
                    note(f"{prefix}{marker} ({elapsed:.3f}s from action)")
                    pending.remove(choices)
            if not pending or elapsed >= timeout:
                break
            time.sleep(.05)
        if phase:
            (work / f"{phase}.log").write_bytes(output)
        if pending:
            missing = ", ".join(" or ".join(choices) for choices in pending)
            raise RuntimeError(f"{prefix}Missing fresh serial evidence: {missing}")

    def keys(codes, *markers, timeout=15):
        observe(lambda: vm.keys(*codes), *markers, timeout=timeout)

    def open_app(name, tag, *markers):
        keys(("alt-spc", ":" + name, "ret"), f"[{tag}] connected", *markers)
        time.sleep(.45)

    def transition(name, up):
        # Leave Network Manager open and untouched. Its live status, the
        # daemon's carrier observation and address changes can race each other.
        note(f"{name}: link {'up' if up else 'down'}")
        if up:
            markers = (DHCP_UP, LEASE, LOCAL) if args.link_cycles else (LEASE, LOCAL)
        else:
            markers = (DHCP_DOWN, WITHDRAWN, DOWN)
        observe(lambda: link(vm, up), *markers, timeout=100 if up else 30, phase=name)
        shot(name)

    boot = ["[BASTION] greeter ready"]
    desktop = ("[DOCK] ready", "[SHELL] ready")
    if model != "none":
        boot.append(f"[NET] OK: {MODELS[model]} eth0")
        if args.virtio_poll:
            boot.append("rx=poll")
        elif args.link_cycles and model == "virtio-net-pci":
            # An unnoticed fallback would not exercise early completion.
            boot.append("rx=msix-irq")
        if args.start_down:
            link(vm, False)
            if args.link_cycles:
                boot.append(DHCP_DOWN)  # No address to withdraw at cold boot.
        else:
            boot.append(LEASE)
    if args.autologin:
        boot.extend(("[BASTION] autologin OK", *desktop))
    note("boot: cont")
    observe(lambda: vm.command("cont"), *boot, timeout=90)
    if not args.autologin:
        if b"[BASTION] autologin OK" in check_guest(vm):
            raise RuntimeError("Automatic sign-in detected; use --autologin")
        keys((":live", "tab", ":live", "ret"), *desktop, timeout=25)
    time.sleep(.65)
    vm.keys("esc")
    vm.command("mouse_move 360 185")
    status = ABSENT if model == "none" else LOCAL
    delayed = model != "none" and args.start_down
    initial = status
    if delayed:
        initial = DOWN if args.link_cycles else (NO_ADDRESS, DOWN)
    open_app("netman", "NETMAN", initial)
    shot("initial")
    if delayed:
        if b"[DHCP] acquired" in check_guest(vm):
            raise RuntimeError("Unexpected DHCP lease before link-up")
        transition("lease", True)
    elif model != "none":
        shot("lease")
    if model != "none" and args.link_cycles:
        for number in range(1, args.link_cycles + 1):
            transition(f"cycle-{number}-down", False)
            transition(f"cycle-{number}-restored", True)
    elif model != "none":
        # Legacy baseline: configuration may persist. A refreshed screenshot
        # alone does not establish carrier loss or DHCP reacquisition.
        link(vm, False)
        note("link down: configuration may persist")
        time.sleep(1.25)
        vm.keys("r")
        shot("unplugged")
        link(vm, True)
        note("link restored: reachability not yet tested")

    vm.keys("ctrl-c")
    shot("copied")
    keys(("esc",), "[NETMAN] exit")
    open_app("settings", "SETTINGS")
    keys(("ctrl-f", ":network", "ret"), "[SETTINGS] page=Network")
    shot("settings")
    # From the navigation item: Refresh, then Open Network Manager.
    keys(("right", "right", "ret"), "[NETMAN] connected", status)
    shot("from-settings")
    keys(("esc",), "[NETMAN] exit")
    time.sleep(.3)  # Let the compositor return focus to Settings.
    keys(("esc",), "[SETTINGS] exit")
    open_app("terminal", "TERM")
    vm.line("ip addr")
    vm.line("ifconfig")
    shot("console")
    note("console captured")
    if model != "none" and not args.ui_only:
        # One cursor for the whole run: never skip a duplicate connection
        # between jobs, or let an earlier success satisfy a later transfer.
        with (work / "fixture.log").open("w+") as events:
            for number in range(1, args.transfers + 1):
                transfer(vm, work, number, events, note)
                shot(f"transfer-{number}" if args.transfers > 1 else "transfer")
            if extra := events.readline():
                raise RuntimeError(f"Unexpected fixture activity: {extra.strip()}")
        if args.transfers > 1:
            shutil.copyfile(work / f"transfer-{args.transfers}.ppm", work / "transfer.ppm")
    log = check_guest(vm)
    if model == "none":
        if b"[DHCP] acquired" in log:
            raise RuntimeError("Unexpected DHCP lease without an adapter")
        return "no interface"
    start = "delayed DHCP" if args.start_down else "DHCP"
    cycles = (f"verified link cycles: {args.link_cycles}" if args.link_cycles
              else "baseline link toggle")
    data = "UI only" if args.ui_only else f"{args.transfers} × {SIZE} bytes returned unchanged"
    return f"{start}, {cycles}, {data}"


def exercise(args, work, model, diagnostics):
    opts = ["-cdrom", str(args.iso.resolve()), "-boot", "order=d", "-S"]
    if model != "none":
        shutil.copyfile(Path(__file__).with_name("network_fixture.py"), work / "reply.py")
        device = f"{model},netdev=lan,id=card,mac=52:54:00:12:34:56"
        if args.virtio_poll:
            device += ",vectors=0"
        opts += ["-netdev", "user,id=lan,restrict=on,ipv6=off,"
                 "guestfwd=tcp:10.0.2.100:80-cmd:python3 reply.py",
                 "-device", device]
    with qemu(work, "network", opts, stderr=diagnostics) as vm:
        start = time.monotonic()

        def note(message):
            line = f"{model} +{time.monotonic()-start:.3f}s {message}"
            print(line, flush=True)
            with (work / "timings.log").open("a") as log:
                print(line, file=log)

        try:
            return drive(vm, args, work, model, note)
        except (RuntimeError, OSError) as exc:
            note(f"FAIL: {exc}")
            with contextlib.suppress(RuntimeError, OSError):
                time.sleep(.55)  # Let the terminal paint curl's diagnostic.
                vm.command("screendump failure.ppm")
            raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--model", choices=["none", *MODELS, "all"], default="all")
    parser.add_argument("--autologin", action="store_true",
                        help="wait for automatic sign-in instead of typing the live login")
    parser.add_argument("--virtio-poll", action="store_true",
                        help="standalone VirtIO control: omit MSI-X and require the RX polling path")
    parser.add_argument("--start-down", action="store_true", help="restore link only after opening Network Manager")
    parser.add_argument("--link-cycles", type=int, metavar="N",
                        help="verify N unplug/restore cycles before transfers, after the first lease; "
                             "require carrier, address withdrawal, fresh DHCP and live Network "
                             "Manager changes; check VirtIO RX mode and fail on Slirp packet loss "
                             "(default: one legacy toggle without these checks)")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--ui-only", action="store_true", help="omit the file transfer")
    mode.add_argument("--transfers", type=int, metavar="N", default=1,
                      help="verified 64 KiB round trips per adapter (default 1; stop on first failure)")
    parser.add_argument("--captures", type=Path)
    args = parser.parse_args()
    if args.virtio_poll and args.model != "virtio-net-pci":
        parser.error("--virtio-poll requires --model virtio-net-pci")
    if args.link_cycles is not None and args.link_cycles < 1:
        parser.error("--link-cycles must be positive")
    if args.transfers < 1:
        parser.error("--transfers must be positive")
    with args.iso.open("rb") as f:
        print(args.iso, hashlib.file_digest(f, "sha256").hexdigest())
    failed = []
    for model in (["none", *MODELS] if args.model == "all" else [args.model]):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            diagnostics = work / "qemu.log"
            try:
                with diagnostics.open("wb") as stderr:
                    result = exercise(args, work, model, stderr)
            except (RuntimeError, OSError) as exc:
                # Each adapter boots in its own VM. One failure shouldn't
                # discard evidence from the other drivers or become a pass.
                failed.append(model)
                print(f"{model} FAIL: {exc}", file=sys.stderr)
                continue
            finally:
                messages = diagnostics.read_text(errors="replace").strip()
                if messages:
                    print(f"{model} QEMU diagnostics:\n{messages}", file=sys.stderr)
                if args.captures:
                    dest = args.captures / model
                    dest.mkdir(parents=True, exist_ok=True)
                    for f in [*work.glob("*.ppm"), *work.glob("*.log")]:
                        shutil.copyfile(f, dest / f.name)
            # TCP can retransmit successfully after exhausting the NIC's RX
            # buffers. Exact bytes alone would miss the VMXNET3 regression.
            if args.link_cycles and "Slirp: Failed to send packet" in messages:
                failed.append(model)
                print(f"{model} FAIL: Slirp packet loss", file=sys.stderr)
                continue
            print(model, "REVIEW:" if messages else "PASS:", result, flush=True)
    if failed:
        raise SystemExit("Failed network checks: " + ", ".join(failed))


if __name__ == "__main__":
    main()
