#!/usr/bin/env python3
"""Compare two local x86-64 rehearsals without touching either image directory."""
import argparse
from pathlib import Path
import runpy
import tempfile
import time

from qemu_guest import qemu

TOOLS = Path(__file__).resolve().parent
live = runpy.run_path(str(TOOLS / "measure-live.py"))
setup = runpy.run_path(str(TOOLS / "test-installer.py"))
checksum = runpy.run_path(str(TOOLS / "check-release.py"))["checksum"]


def phases(iso, desktop, work):
    """Separate high-frequency serial probe; don't perturb the standard idle sample."""
    markers = ["[SERIAL]", "[BOOT] kernel init", "vigil-enter"]
    if desktop:
        markers += ["[BASTION] greeter ready", "[LUMEN] ready", "[DOCK] ready", "[SHELL] ready"]
    else:
        markers.append("login:")
    start = time.monotonic()
    seen = {}
    with qemu(work, "phases", ["-accel", "tcg", "-cdrom", str(iso), "-boot", "order=d"]) as vm:
        while len(seen) != len(markers):
            data = vm.log.read_bytes()
            elapsed = time.monotonic() - start
            if elapsed > 60 or b"PANIC" in data or b"[VIGIL-ERROR]" in data:
                raise RuntimeError(f"boot failed: {data[-1000:]!r}")
            for marker in markers:
                if marker.encode() in data:
                    seen.setdefault(marker, elapsed)
            time.sleep(.005)
        print(" ".join(f"{key}={seen[key]:.3f}s" for key in markers), flush=True)
        if desktop:
            dialogs(vm)


def dialogs(vm):
    """Count real app round trips with a visible client and a restored desktop."""
    ui = live["Desktop"](vm, None)
    vm.keys("esc")
    vm.command("mouse_move 350 180")
    time.sleep(.7)

    def sample():
        frame = ui.screen()
        return b"".join(frame[(y*1280+470)*3:(y*1280+810)*3:12] for y in range(320, 440, 4))

    background = sample()
    before, _ = live["usage"](vm.pid)
    for _ in range(10):
        vm.keys("ctrl-alt-r")
        vm.expect("[RUN] connected", 8)
        time.sleep(.35)
        if sum(a != b for a, b in zip(background, sample())) < 1000:
            raise RuntimeError("Run connected without a visible window")
        vm.keys("esc")
        vm.expect("[RUN] exit", 8)
        time.sleep(.25)
        if sample() != background:
            raise RuntimeError("Run did not restore the desktop")
    after, _ = live["usage"](vm.pid)
    print(f"10 visible Run open/close cycles: host CPU time={after-before:.3f}s", flush=True)


def install(iso, desktop, encrypted, work):
    # Only a new private file. Use the same real wizard, confirmation timer,
    # GPT verification and plaintext filesystem checks as the lifecycle driver.
    args = argparse.Namespace(iso=iso, desktop=desktop, encrypted=encrypted,
                              session=False, lifecycle=False, nvme4k=False, captures=None)
    disk = work / "disk.raw"
    with disk.open("xb") as target:
        target.truncate(192 << 20)
    with setup["boot"](work, args, True) as vm:
        setup["install"](vm, args, "vblk0", {disk: setup["digest"](disk)})
    setup["check_disk"](work, disk, 512, encrypted, desktop)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("test", choices=["live", "phases", "plain", "encrypted"])
    parser.add_argument("--profile", choices=["desktop", "server"])
    parser.add_argument("--runs", type=int, help="runs per image; default 3 live/phase, 2 install")
    args = parser.parse_args()
    if not __debug__ or (args.runs is not None and args.runs < 1):
        parser.error("positive run count and enabled assertions required")
    runs = args.runs or (3 if args.test in ("live", "phases") else 2)
    for profile in ([args.profile] if args.profile else ["server", "desktop"]):
        desktop = profile == "desktop"
        pair = []
        for label, folder in [("baseline", args.baseline), ("candidate", args.candidate)]:
            iso = (folder / f"loricaos-{profile}-2.0.0.iso").resolve(strict=True)
            print(label, folder, end=" ", flush=True)
            checksum(iso, (folder / "SHA256SUMS").read_text())
            pair.append((label, iso))
        for trial in range(runs):
            for label, iso in (reversed(pair) if trial % 2 else pair):
                print(profile, args.test, trial + 1, label, end=" ", flush=True)
                with tempfile.TemporaryDirectory() as tmp:
                    work = Path(tmp)
                    if args.test == "live":
                        live["measure"](iso, "autologin" if desktop else "server", work)
                    elif args.test == "phases":
                        phases(iso, desktop, work)
                    else:
                        install(iso, desktop, args.test == "encrypted", work)


if __name__ == "__main__":
    main()
