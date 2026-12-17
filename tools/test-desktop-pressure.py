#!/usr/bin/env python3
"""Diskless Afterglow desktop load check on a 1280x800 x86 autologin ISO."""
import argparse
import hashlib
import json
from pathlib import Path
import runpy
import subprocess
import tempfile
import time

from qemu_guest import qemu


Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]
MEMORY = (2048, 1536, 1024, 768, 512, 384, 256)
DOCUMENT = ("314159", "271828")


def read_terminal(pixels, lines, mib):
    """Read actual Terminal output; the graphical PTY isn't on serial.

    After Ctrl+L, row 1 is the output of `echo 0123456789`. Use it as
    the digit key for this frame, not a font file or an OCR dependency.
    """
    def cell(row, column):
        # Left tile, 8x16 cells. Green separates the light text from glass.
        x, y = 13 + column * 8, 77 + row * 16
        return b"".join(pixels[(1280*j+x)*3+1:(1280*j+x+8)*3:3]
                        for j in range(y, y+16))

    digits = [cell(1, i) for i in range(10)]
    if any(max(glyph) < 100 for glyph in digits):
        raise RuntimeError("missing Terminal calibration digits")

    def number(row, column):
        value = ""
        for i in range(8):
            glyph = cell(row, column+i)
            if max(glyph) < 100:  # space following the number
                if value:
                    return value
                break
            # Allow small differences from the translucent backdrop, not
            # a best guess if a glyph is missing, damaged or ambiguous.
            matches = [str(n) for n, ref in enumerate(digits)
                       if all(abs(a-b) <= 40 for a, b in zip(glyph, ref))]
            if len(matches) != 1:
                break
            value += matches[0]
        raise RuntimeError(f"unreadable Terminal number at row {row}, column {column}")

    # `cat /proc/meminfo [work.txt]`: MemTotal, MemFree, MemAvailable.
    total, free, available = (int(number(row, 16)) for row in (3, 4, 5))
    # Allow for memory outside the guest's managed pages, not another tier.
    if not (0 < free == available < total and 0 <= mib*1024 - total < 32*1024
            and total % 4 == free % 4 == 0):
        raise RuntimeError(f"invalid guest meminfo: {total}, {free}, {available} KiB")
    for row, expected in enumerate(lines, 6):
        if number(row, 0) != expected:
            raise RuntimeError(f"wrong work.txt contents at Terminal row {row}")
    return dict(total_kib=total, free_kib=free, used_kib=total-free)


def sample(ui, phase, lines, mib):
    vm = ui.vm
    vm.keys("ctrl-l")
    vm.line("echo 0123456789")
    vm.line("cat /proc/meminfo" + (" work.txt" if lines else ""))
    deadline = time.monotonic() + 8
    while True:
        time.sleep(.25)
        pixels = ui.screen(phase)
        try:
            ui.check_close(pixels, 640, 34)
            memory = read_terminal(pixels, lines, mib)
            break
        except RuntimeError as error:
            if time.monotonic() >= deadline:
                raise RuntimeError(f"{phase}: {error}") from error
    print(f"{mib} MiB {phase}: {memory['total_kib']} total, {memory['free_kib']} free, "
          f"{memory['used_kib']} used KiB", flush=True)
    return memory


def exercise(vm, captures, mib):
    ui = Desktop(vm, captures)

    def action(marker, *keys):
        vm.offset = vm.log.stat().st_size
        vm.keys(*keys)
        vm.expect(marker, 10)
        time.sleep(.5)

    def launch(query, tag):
        action(f"[{tag}] connected", "alt-spc", ":" + query, "ret")

    def focus(query):
        # The Windows scope activates an existing client, never a new one.
        vm.keys("alt-spc", "ctrl-w", ":" + query, "ret")
        time.sleep(.65)

    vm.expect("[BASTION] autologin OK for live", 60)
    vm.expect("[DOCK] ready", 20)
    time.sleep(1)
    vm.keys("esc")
    launch("term", "TERM")
    vm.keys("alt-1")
    time.sleep(.6)
    base = sample(ui, "base", (), mib)

    launch("files", "FILES")
    vm.keys("alt-2")
    time.sleep(.6)
    tiles = ui.screen("tiles")
    for edge in (640, 1280):
        ui.check_close(tiles, edge, 34)
    action("[FILES] op=create path=/home/live/work.txt",
           "ctrl-e", ":work", "dot", ":txt", "ret")
    vm.expect("[EDIT] connected", 10)
    action("[EDIT] saved /home/live/work.txt (2 lines)", ":" + DOCUMENT[0], "ret", "ctrl-s")
    launch("calc", "CALC")
    launch("settings", "SETTINGS")
    launch("sysmon", "SYSMON")
    action("[SYSMON] matches=1", "ctrl-f", ":calculator", "ret")
    ui.screen("monitor")
    vm.keys("esc")  # clear the filter, leaving System Monitor running
    focus("term")
    loaded = sample(ui, "loaded", DOCUMENT[:1], mib)
    focus("edit")
    action("[EDIT] saved /home/live/work.txt (3 lines)", ":" + DOCUMENT[1], "ret", "ctrl-s")
    ui.screen("edited")

    for query, tag in (("sys", "SYSMON"), ("sett", "SETTINGS"), ("calc", "CALC"),
                       ("edit", "EDIT"), ("fil", "FILES")):
        focus(query)
        action(f"[{tag}] exit", "esc")
        # Files launched Editor; the other four are children of Lumen.
        vm.expect("[FILES] reaped" if tag == "EDIT" else "[LUMEN] reaped", 8)
    warm = sample(ui, "warm", DOCUMENT, mib)

    log = vm.log.read_bytes()
    for marker in (b"PANIC", b"out of memory", b"[SIGNAL]", b"[VIGIL-ERROR]", b"[LUMEN-ERROR]",
                   b"compositor connection lost", b"[TERM] exit", b"[EDIT] file error"):
        if marker in log:
            raise RuntimeError(f"unexpected guest diagnostic: {marker.decode()}")
    for marker in ("[BASTION] autologin OK", "[LUMEN] ready", "[DOCK] ready", "[SHELL] ready",
                   "[TERM] connected", "[FILES] connected", "[EDIT] connected",
                   "[CALC] connected", "[SETTINGS] connected", "[SYSMON] connected"):
        if log.count(marker.encode()) != 1:
            raise RuntimeError(f"missing or repeated {marker}")
    if not (base["total_kib"] == loaded["total_kib"] == warm["total_kib"] and
            loaded["free_kib"] < min(base["free_kib"], warm["free_kib"])):
        raise RuntimeError("expected constant total and less free memory with all clients open")
    return dict(base=base, loaded=loaded, warm=warm)


def run(iso, mib, work):
    options = ["-accel", "tcg", "-cdrom", str(iso), "-boot", "order=d"]
    with qemu(work, "serial", options, ram_mib=mib) as vm:
        return exercise(vm, work, mib)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--memory", type=int, choices=MEMORY, nargs="+", default=MEMORY,
                        help="MiB per boot (default: all sizes in descending order)")
    parser.add_argument("--captures", type=Path, help="save PPMs, serial logs and results")
    args = parser.parse_args()
    if not args.iso.is_file() or len(set(args.memory)) != len(args.memory):
        parser.error("expected a desktop ISO and distinct memory sizes")
    with args.iso.open("rb") as image:
        digest = hashlib.file_digest(image, "sha256").hexdigest()
    print(f"{args.iso}: SHA-256 {digest}", flush=True)
    for mib in args.memory:
        with tempfile.TemporaryDirectory() as tmp:
            work = (args.captures or Path(tmp)) / f"{mib}MiB"
            try:
                work.mkdir(parents=True)
                measurements = run(args.iso.resolve(), mib, work)
                result = dict(iso_sha256=digest, ram_mib=mib, **measurements)
                (work / "result.json").write_text(json.dumps(result, indent=2) + "\n")
            except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
                raise SystemExit(f"{mib} MiB FAIL: {error}") from error
        print(f"{mib} MiB PASS: six clients, saved document, warm return", flush=True)


if __name__ == "__main__":
    main()
