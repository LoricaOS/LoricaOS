#!/usr/bin/env python3
"""Exercise Glyph's two v2 clients on a prebuilt live ISO. No host disks."""
import argparse
from pathlib import Path
import tempfile
import time

from qemu_guest import qemu
from glass_reference import backdrop, canvas, paper


def run(iso, size, light, output, directory, session=False, glass=False):
    width, height = map(int, size.split("x"))
    scale = {900: 1.25, 1080: 1.5, 1200: 1.75, 1440: 2}.get(height, 1)
    output.mkdir(parents=True, exist_ok=True)
    disk = directory / "empty.raw"
    with disk.open("xb") as f:
        f.truncate(192 << 20)
    options = ["-cdrom", str(iso.resolve()), "-boot", "order=d",
               "-drive", "if=none,id=root,file=empty.raw,format=raw",
               "-device", "virtio-blk-pci,drive=root"]
    with qemu(directory, "design", options) as vm:
        def shot(name):
            time.sleep(.5)
            path = directory / "frame.ppm"
            path.unlink(missing_ok=True)
            vm.command("screendump frame.ppm")
            data = path.read_bytes()
            magic, dims, depth, pixels = data.split(b"\n", 3)
            assert (magic, dims, depth) == (b"P6", f"{width} {height}".encode(), b"255")
            assert len(pixels) == width * height * 3
            (output / (name + ".ppm")).write_bytes(data)
            return pixels

        def client(frame, w, h, setup=False):
            # The compositor centers these fixed windows in the work area.
            # Omit the title, border and unrelated desktop changes.
            x = (width-w)//2
            # Setup centers its opaque form in the full framebuffer.
            y = (height-h)//2 if setup else 34 + max(0, (height-34-96-h-32)//2) + 31
            assert x >= 0 and y+h <= height-(0 if setup else 96)
            rows = [frame[(i*width+x)*3:(i*width+x+w)*3] for i in range(y, y+h)]
            expected = bytes(paper(light))
            if setup:
                assert rows[int(14*scale)][-90:-87] == expected, "wrong Setup form position"
                return rows
            if glass:
                blur = backdrop(desktop, width, (x-1, y-31, w+2, h+32))
                expected = bytes(canvas(light, blur(x+w-8, y+4)))
            assert rows[4][-24:-21] == expected, "wrong theme or client geometry"
            return rows

        vm.expect(f"[FB] OK: {size}x32", 45)
        if session:
            vm.expect("[BASTION] greeter ready", 45)
            initial = shot("greeter")
            vm.keys(":live", "tab", ":wrong", "ret")
            vm.expect("[BASTION] sign-in declined", 10)
            assert shot("retry") != initial
            vm.keys(":live", "ret")
        vm.expect("[DOCK] ready", 45)
        time.sleep(.6)
        vm.keys("esc")
        desktop = shot("desktop") if glass else None
        vm.keys("alt-spc", ":calc", "ret")
        cw, ch = int(400*scale), min(int(540*scale), height-162)
        vm.expect(f"[CALC] connected {cw}x{ch}", 10)
        start = client(shot("start"), cw, ch)
        vm.keys("h")
        empty = client(shot("empty"), cw, ch)
        vm.keys("h", ":128", "shift-8", ":24", "ret")
        result = client(shot("basic"), cw, ch)
        # Compare the display to direct entry of 3072, not just a changed frame.
        vm.keys("c", ":3072")
        direct = client(shot("direct"), cw, ch)
        region = slice(int(98*scale), int((135 if ch == 438 else 160)*scale))
        assert result[region] == direct[region] != start[region], "128 × 24"
        if session:
            vm.keys("ctrl-alt-l")
            vm.expect("[BASTION] lock ready", 10)
            locked = shot("lock")
            assert locked != initial
            vm.keys(":live", "ret")
            vm.expect("[LUMEN] session resumed", 10)
            assert client(shot("resume"), cw, ch) == direct, "Calculator changed across lock"
        vm.keys("h")
        assert client(shot("history"), cw, ch) != empty
        vm.keys("h", "c", "8", "slash", "0", "ret")
        error = client(shot("division"), cw, ch)
        vm.keys("c")
        assert client(shot("cleared"), cw, ch)[region] == start[region] != error[region]
        vm.keys(":" + "1234567890"*5)
        long_value = client(shot("long"), cw, ch)
        # Long values must not paint into the window margins.
        for row, original in zip(long_value[region], start[region]):
            assert row[:24] == original[:24] and row[-24:] == original[-24:]
        vm.keys("c", "tab", "tab")
        shot("focus")
        vm.keys("ret")
        science = client(shot("scientific"), cw, ch)
        vm.keys("m")
        assert client(shot("programmer"), cw, ch) != science
        vm.keys("esc")
        vm.expect("[CALC] exit", 10)
        vm.keys("ctrl-alt-i")
        vm.expect("[INSTALLER] screen=1", 10)
        vm.expect("[LUMEN] installer ready", 10)
        shot("welcome")
        vm.keys("ret")
        vm.expect("[INSTALLER] screen=2", 10)
        shot("storage")
        vm.keys("ret")
        vm.expect("[INSTALLER] screen=3", 10)
        w, h = int(760*scale), int(436*scale)
        client(shot("account"), w, h, setup=True)
        red = bytes.fromhex("af1d37" if light else "ff9199")
        vm.keys(":" + "r"*32, "tab")
        overflow = client(shot("overflow"), w, h, setup=True)
        assert red in overflow[int(148*scale)], "overflow did not mark username"
        vm.keys("backspace", "ret", ":testpass", "ret", ":test", "ret")
        mismatch = client(shot("mismatch"), w, h, setup=True)
        assert red in mismatch[int(314*scale)] and red not in mismatch[int(148*scale)]
        vm.keys(":pass", "ret")
        vm.expect("[INSTALLER] screen=4", 10)
        shot("security")
        vm.keys("ret")
        vm.expect("[INSTALLER] review disk=vblk0 encrypted=1", 10)
        disabled = client(shot("disabled"), w, h, setup=True)
        vm.keys(":vblk0", "ret")
        review = client(shot("review"), w, h, setup=True)
        danger = bytes.fromhex("b42340")
        assert danger not in disabled[int(400*scale)] and danger in review[int(400*scale)]
        vm.keys("esc", "esc", "esc", "esc", "esc")
        vm.expect("[INSTALLER] cancelled", 10)
        if session:
            time.sleep(.6)
            vm.keys("ctrl-alt-q")
            vm.expect("[LUMEN] confirm sign-out", 8)
            vm.keys("tab", "ret")
            vm.expect("[BASTION] session ended", 8)
            vm.expect("[BASTION] greeter ready", 10)
            shot("signed-out")
            print(f"{size}: PASS (greeter, retry, lock, resume, sign-out)")
    with disk.open("rb") as f:
        while chunk := f.read(1 << 20):
            assert not chunk.strip(b"\0"), "unexpected write before erasure"
    print(f"{size} {'light' if light else 'dark'}: PASS (Calculator, Setup, cancel)")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Assertions required; run without -O")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--size", choices=["800x600", "1280x800", "1600x900", "1920x1080",
                                           "1920x1200", "2560x1440"], default="1280x800")
    parser.add_argument("--light", action="store_true", help="expect a light-themed ISO")
    parser.add_argument("--session", action="store_true", help="exercise Bastion on session-test media")
    parser.add_argument("--glass", action="store_true", help="expect full glass, not the Pass 05 solid canvas")
    parser.add_argument("--captures", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        run(args.iso, args.size, args.light, args.captures, Path(tmp), args.session, args.glass)
