#!/usr/bin/env python3
"""Measure input to visible pixels on the 1280×800 diskless QEMU desktop.

No guest hooks, tracing build or host drives. The same UI actions run on
the 1.6.2 release and v2. Times include emulator scheduling and observation;
they are not native draw times, scanout times or physical input latency.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import runpy
from statistics import median
import subprocess
import tempfile
import time

from qemu_guest import qemu


Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]
WIDTH, HEIGHT = 1280, 800
LEGACY = "01536bf20e73adba890ab9aa810f4180a7e6da21aef29a923a2cf046bc9dd33e"
AFTERGLOW = "43bf8ed8a87444666ae683846bfc2f9f2819894e2bb9312e7fee9a594d70db2e"
DEADLINE = 1000/60


def summary(samples):
    return dict(n=len(samples), median_ms=round(median(samples), 3),
                p95_ms=round(sorted(samples)[math.ceil(.95*len(samples))-1], 3),
                max_ms=max(samples), over_16_7_ms=sum(x > DEADLINE for x in samples),
                over_33_3_ms=sum(x > 2*DEADLINE for x in samples))


class Display:
    """Read a small horizontal strip of the standard VGA display.

    A full screendump for every poll would itself take several milliseconds.
    Validate the mode, device, stride, XRGB byte order and sampled bytes
    against QEMU's PPM output before timing each action.
    """
    def __init__(self, vm):
        self.vm = vm
        self.ui = Desktop(vm, None)
        self.strip = vm.log.parent / "strip.xrgb"
        vga = re.search(rb"VGA controller: PCI device 1234:1111[^B]+BAR0: "
                        rb"32 bit prefetchable memory at (0x[0-9a-f]+) \[(0x[0-9a-f]+)\]",
                        vm.command("info pci"))
        if not vga or int(vga[2], 16)-int(vga[1], 16)+1 < WIDTH*HEIGHT*4:
            raise RuntimeError("expected QEMU standard VGA scanout")
        self.base = int(vga[1], 16)
        self.cost = []

    def row(self, x, y, width):
        if not (0 <= y < HEIGHT and 0 <= x < x+width <= WIDTH):
            raise ValueError("sample outside display")
        offset = 4*(y*WIDTH+x)
        command = f"pmemsave 0x{self.base+offset:x} {4*width} {self.strip.name}"

        def sample():
            self.strip.unlink(missing_ok=True)
            self.vm.command(command)
            pixels = self.strip.read_bytes()
            if len(pixels) != 4*width:
                raise RuntimeError("short VGA sample")
            return pixels

        screen = self.ui.screen()
        rgb = screen[offset//4*3:offset//4*3+3*width]
        pixels = sample()
        if any(pixels[c::4] != rgb[2-c::3] for c in range(3)):
            raise RuntimeError(f"VGA/PPM mismatch at {x},{y}")
        for _ in range(6):
            start = time.monotonic_ns()
            sample()
            self.cost.append((time.monotonic_ns()-start)/1e6)
        return sample

    def measure(self, count, name, add, remove, region, *, blink=False):
        """Warm both states. Time a transition only when its prior state is visible."""
        read = self.row(*region)
        before = read()
        self.vm.command(add)
        time.sleep(.32)
        after = read()
        self.vm.command(remove)
        time.sleep(.32)
        if before == after or (not blink and read() != before):
            raise RuntimeError(f"{name}: no reversible visual change in {region}")
        # The prompt cursor occupies the target cell until the new character
        # appears. On removal the cursor may be in either phase, but a typed
        # glyph must always have exactly the calibrated foreground pixels.
        if blink and (read() == after or len(set(after[2::4])) < 2):
            raise RuntimeError(f"{name}: expected a glyph, not a solid cursor")
        times = []
        for i in range(count+2):
            for insert, action in ((True, add), (False, remove)):
                start = time.monotonic_ns()
                self.vm.command(action)
                while True:
                    row = read()
                    elapsed = (time.monotonic_ns()-start)/1e6
                    if elapsed > 1500:
                        raise RuntimeError(f"{name}: no target pixels for {action} in {region}")
                    expected = after if insert else before
                    if row == expected or (blink and not insert and row != after):
                        break
                    time.sleep(.0006)
                if insert and i >= 2:
                    times.append(round(elapsed, 3))
                # Keep keyboard make/break pairs distinct, irrespective of latency.
                time.sleep(.055)
        print(name, summary(times), flush=True)
        return dict(region=region, samples_ms=times, **summary(times))


def run(iso, count, ram, digest, loaded):
    legacy = digest == LEGACY
    with tempfile.TemporaryDirectory() as tmp, qemu(
            Path(tmp), "bench", ["-accel", "tcg", "-cdrom", str(iso.resolve()),
                                 "-boot", "order=d"], ram_mib=ram) as vm:
        vm.expect("[FB] OK: 1280x800x32", 60)
        vm.expect("[DOCK] ready", 30)
        time.sleep(1.1)
        screen = Display(vm)
        if legacy:
            screen.ui.click(455, 95)  # close v1 About
        else:
            vm.keys("esc")
        screen.ui.move(1054, 620)
        times = {}

        def typing(name, region, key="b", blink=False):
            times[name] = screen.measure(count, name, f"sendkey {key} 15",
                                         "sendkey backspace 15", region, blink=blink)

        def run_prompt():
            vm.keys("ctrl-alt-r")
            vm.expect("[RUN] connected", 10)
            time.sleep(.6)

        if loaded:
            # A second boot with a periodically refreshing client behind
            # the editor. Both versions launch by the same Run queries.
            for app, tag in (("files", "FILES"), ("sysmon", "SYSMON")):
                run_prompt()
                vm.keys(":" + app, "ret")
                vm.expect(f"[{tag}] connected", 12)
                time.sleep(.85)
        search = (437, 413, 64) if legacy else (465, 346, 64)
        run_prompt()
        if not loaded:
            vm.keys("a")
            time.sleep(.35)
            typing("run", search)
            vm.keys("backspace")
        vm.keys(":editor", "ret")
        vm.expect("[EDIT] connected 640x460", 10)
        time.sleep(.7)
        vm.keys("a")
        time.sleep(.35)
        # Tabs added a 30px strip below the Editor toolbar in Stride.
        editor_y = 245 if digest == AFTERGLOW else 275
        if loaded:
            # V2 cascades colliding title bars by 32 pixels.
            typing("editor-over-monitor", (331, 232, 64) if legacy else (412, editor_y+32, 64))
            if b"[SYSMON] exit" in vm.log.read_bytes():
                raise RuntimeError("monitor exited during load")
        else:
            typing("editor", (331, 232, 64) if legacy else (380, editor_y, 64))
            screen.ui.move(550, 169 if legacy else 138)
            vm.command("mouse_button 1")
            time.sleep(.2)
            vm.command("mouse_move 12 0")  # clear the title's drag threshold
            time.sleep(.35)
            times["drag"] = screen.measure(count, "drag", "mouse_move 16 0", "mouse_move -16 0",
                                           (320, 340, 80))
            vm.command("mouse_button 0")
            time.sleep(.5)
            screen.ui.move(1054, 620)
            vm.keys("ctrl-alt-t")
            time.sleep(.9)
            vm.keys("c")
            time.sleep(.4)
            typing("quick-terminal", (150, 214, 7) if legacy else (300, 252, 8), blink=True)
            vm.keys("ctrl-alt-t")
            time.sleep(.45)
            run_prompt()
            vm.keys(":calc", "ret")
            vm.expect("[CALC] connected 400x540", 12)
            time.sleep(.8)
            vm.keys("1")
            time.sleep(.35)
            typing("calculator-over-editor", (770, 181, 64) if legacy else (749, 230, 64), key="2")
            run_prompt()
            vm.keys("a")
            time.sleep(.35)
            typing("run-over-both", search)
        if any(mark in vm.log.read_bytes() for mark in (b"PANIC", b"LUMEN-ERROR", b"VIGIL-ERROR")):
            raise RuntimeError("guest failure")
        return dict(iso=iso.name, sha256=digest, profile="1.6.2" if legacy else "v2",
                    ram_mib=ram, mode="1280x800x32", cpus=2, accel="tcg",
                    qemu=subprocess.check_output(["qemu-system-x86_64", "--version"],
                                                 text=True).splitlines()[0],
                    observer=summary(screen.cost), actions=times)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--samples", type=int, default=30, help="per action per boot")
    parser.add_argument("--ram", type=int, default=1536, choices=(256, 512, 1024, 1536, 2048))
    parser.add_argument("--loaded", action="store_true", help="type over live System Monitor and Files")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if not 1 <= args.samples <= 1000:
        parser.error("choose 1–1000 samples per action")
    with args.iso.open("rb") as image:
        digest = hashlib.file_digest(image, "sha256").hexdigest()
    result = run(args.iso, args.samples, args.ram, digest, args.loaded)
    print("observer", result["observer"])
    args.output.write_text(json.dumps(result, indent=2)+"\n")
