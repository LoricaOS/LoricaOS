#!/usr/bin/env python3
"""Exercise Lumen app menus or the document workflow on a diskless desktop.

The evidence is emitted by the apps after acting on the menu command, not
by the compositor on dispatch. No host disk or network. Only --probe uses
the optional diagnostic client, which must be enabled on a test image.
"""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import tempfile
import time

from qemu_guest import qemu


def pointer(pixels):
    # White runs with a black outline, relative to the hotspot. A drag
    # changes the sprite halfway through a gesture. Check two more rows
    # to reject icons and text. Use the central shaft near a snap edge.
    shapes = (
        ((1, 10, 10), (1, 9, 9), (1, 8, 8)),       # arrow
        ((-3, 10, 12), (-2, 11, 11), (0, 3, 2)),  # hand
        ((-3, -6, 5), (0, 0, 1), (-3, 6, 5)),     # text
        ((-3, -4, 7), (-2, -5, 5), (-3, 4, 7)),     # resize N/S
        ((-6, 0, 14), (-5, -1, 3), (-5, 1, 3)),   # resize E/W
        ((-5, -5, 5), (0, 0, 1), (1, 5, 5)),      # diagonal
        ((1, -5, 5), (0, 0, 1), (-5, 5, 5)),
        ((-2, -4, 5), (0, -3, 1), (-2, 4, 5)),    # move
        ((-6, 0, 5), (0, -3, 1), (0, 3, 1)),      # selection
    )
    for shape in shapes:
        runs = [(dx, dy, bytes(3) + b"\xff"*(3*n) + bytes(3)) for dx, dy, n in shape]
        dx, dy, needle = runs[0]
        for match in re.finditer(needle, pixels):
            if match.start() % 3:
                continue
            pos = match.start()//3 + 1 - dx - 1280*dy
            if all(pixels.startswith(run, 3*(pos+x-1+1280*y)) for x,y,run in runs[1:]):
                return pos % 1280, pos // 1280
    return None


class Desktop:
    def __init__(self, vm, captures):
        self.vm = vm
        self.captures = captures
        self.frame = vm.log.parent / "screen.ppm"

    def screen(self, name=None):
        self.frame.unlink(missing_ok=True)
        self.vm.command("screendump screen.ppm")
        header, size, depth, pixels = self.frame.read_bytes().split(b"\n", 3)
        if (header, size, depth) != (b"P6", b"1280 800", b"255") or len(pixels) != 1280*800*3:
            raise RuntimeError(f"Expected the standard 1280x800 live desktop, got {size!r}")
        if self.captures and name:
            shutil.copyfile(self.frame, self.captures / (name + ".ppm"))
        return pixels

    @staticmethod
    def check_close(pixels, right, top, tolerance=0):
        """Find both diagonals by local contrast, even in a neighboring tile's shadow."""
        def ink(x, y):
            i = (1280*y+x)*3
            return sum(pixels[i:i+3])

        def cross(x, y):
            # Require a consistent foreground on both diagonals, with
            # background above and beside them. A flat occluding rectangle
            # can have strong contrast against the title bar too.
            direction = 1 if ink(x, y) > ink(x, y-7) else -1
            for i in range(-4, 5):
                for sign in (-1, 1):
                    row = y + sign*i
                    stroke = ink(x+i, row)
                    for bg in (ink(x+i, y-7), ink(x-7, row)):
                        if direction*(stroke-bg) <= 150:
                            return False
            return True

        delta = range(-tolerance, tolerance+1)
        if not any(cross(right-17+dx, top+15+dy) for dy in delta for dx in delta):
            raise RuntimeError(f"Missing close control near ({right-17},{top+15})")

    def move(self, x, y):
        # Relative PS/2 input is accelerated and coalesced by the desktop.
        # Find the Glyph pointer by its black and white sprite, then correct
        # any drift before clicking. Do not mistake a missed click for a freeze.
        previous = None
        for _ in range(16):
            location = pointer(self.screen())
            if location:
                cx, cy = location
                dx, dy = x - cx, y - cy
                if abs(dx) <= 2 and abs(dy) <= 2:
                    return
                # A busy guest can show the same frame twice. Repeating
                # a long relative move then leaves only a sliver of the
                # sprite on screen, with no way to measure the overshoot.
                if previous != location:
                    divisor = max(1.5, abs(dx)/210, abs(dy)/210)
                    self.vm.command(f"mouse_move {round(dx/divisor)} {round(dy/divisor)}")
                    previous = location
                else:
                    previous = None
            time.sleep(.13)
        if self.captures:
            self.screen("pointer-failure")
        raise RuntimeError(f"Cannot position Glyph pointer at {x},{y}")

    def click(self, x, y):
        self.move(x, y)
        self.vm.command("mouse_button 1")
        time.sleep(.12)
        self.vm.command("mouse_button 0")
        time.sleep(.30)

    def sign_in(self):
        vm = self.vm
        vm.expect("[BASTION] greeter ready", 60)
        self.screen("greeter")
        vm.keys(":live", "tab", ":wrong", "ret")
        vm.expect("[BASTION] sign-in declined", 10)
        time.sleep(.3)
        self.screen("retry")
        vm.keys(":live")
        time.sleep(.2)
        self.screen("masked")
        # Bastion hides the pointer until its first movement.
        vm.command("mouse_move 12 12")
        time.sleep(.3)
        self.click(308, 553)
        vm.expect("[LUMEN] ready", 15)
        print("Manual live sign-in: retry and pointer submit: PASS")

    def panels(self):
        vm = self.vm
        vm.keys("ctrl-alt-t")
        time.sleep(.8)
        for panel, service in (("lumen-shell", "SHELL"), ("citadel-dock", "DOCK")):
            vm.offset = vm.log.stat().st_size
            vm.line("vigictl restart " + panel)
            vm.expect(f"[{service}] ready", 10)
        vm.keys("ctrl-alt-t")
        time.sleep(.6)
        self.click(1161, 17)
        self.screen("notifications")
        self.click(1080, 123)
        vm.expect("[SHELL] opened desktop guide", 5)
        time.sleep(.4)
        guide = self.screen("guide")
        vm.keys("esc")
        time.sleep(.5)
        if guide == self.screen():
            raise RuntimeError("The desktop guide did not close")
        self.click(1220, 16)
        self.screen("controls")
        vm.keys("esc")
        time.sleep(.35)
        self.click(99, 17)
        time.sleep(.35)
        self.screen("overview")
        vm.keys(":calc", "ret")
        vm.expect("[CALC] connected", 8)
        time.sleep(.45)
        vm.keys("esc")
        time.sleep(.5)
        print("Restart both panels, act on notification, launch via Overview: PASS")

    def drag(self, x, y, edge):
        self.move(x, y)
        self.vm.command("mouse_button 1")
        time.sleep(.15)
        # Both the move sprite and the resize cursor after release can
        # be clipped by a snap edge. Only measure them away from it.
        step = -80 if edge < 50 else 80 if edge > 1230 else 0
        self.move(max(50, min(edge, 1230)), 202)
        if step:
            self.vm.command(f"mouse_move {step} 0")
            time.sleep(.2)
        self.vm.command("mouse_button 0")
        time.sleep(.65)
        if step:
            self.vm.command(f"mouse_move {-step} 0")
            time.sleep(.25)

    def session(self):
        vm = self.vm
        vm.keys("ctrl-alt-r")
        vm.expect("[RUN] connected", 8)
        vm.keys(":mana")
        time.sleep(.4)
        self.screen("run")
        self.click(650, 413)
        vm.expect("[RUN] launch filemanager", 5)
        vm.expect("[FILES] connected", 8)
        time.sleep(.5)
        self.drag(460, 128, 3)
        self.click(760, 750)
        vm.expect("[EDIT] connected", 8)
        time.sleep(.5)
        self.drag(460, 138, 1276)
        vm.keys(":lorica")
        self.click(580, 750)  # activate the existing left tile via its pin
        self.file_action("tiled-files")
        vm.keys(":session", "ret")
        vm.expect("[FILES] op=mkdir path=/home/live/session", 5)
        vm.keys("alt-spc", ":editor", "ret")
        time.sleep(.6)
        vm.keys("ctrl-s")
        vm.expect("[EDIT] saved /home/live/untitled.txt", 5)
        self.move(635, 704)
        time.sleep(.45)
        tiled = self.screen("workspace")
        for edge in (640, 1280):
            self.check_close(tiled, edge, 34)
        vm.keys("ctrl-alt-l")
        vm.expect("[BASTION] lock ready", 10)
        time.sleep(.4)
        self.screen("locked")
        vm.keys(":wrong", "ret")
        vm.expect("[BASTION] sign-in declined", 8)
        time.sleep(.4)
        self.screen("lock-retry")
        vm.keys(":live", "ret")
        vm.expect("[LUMEN] session resumed", 10)
        time.sleep(.7)
        resumed = self.screen("resumed")
        if tiled[70*1280*3:680*1280*3] != resumed[70*1280*3:680*1280*3]:
            raise RuntimeError("Tiled client contents changed across lock")
        print("Run, both tiles, focus actions, lock, retry and pixel-identical resume: PASS")
        vm.keys("ctrl-alt-q")
        vm.expect("[LUMEN] confirm sign-out", 5)
        vm.keys("ret")  # cancel is the default
        time.sleep(.35)
        self.click(30, 17)
        self.screen("system")
        self.click(100, 294)
        vm.expect("[LUMEN] confirm sign-out", 5)
        time.sleep(.4)
        self.screen("sign-out")
        vm.keys("tab", "ret")
        vm.expect("[LUMEN] signed out", 8)
        vm.expect("[BASTION] session ended", 8)
        vm.expect("[BASTION] greeter ready", 10)
        self.screen("signed-out")
        start = vm.offset
        vm.keys(":live", "ret", ":live", "ret")
        for service in ("LUMEN", "SHELL", "DOCK"):
            vm.offset = start
            vm.expect(f"[{service}] ready", 15)
        time.sleep(.5)
        self.click(700, 750)
        vm.expect("[CALC] connected", 8)
        if b"VIGIL-ERROR" in vm.log.read_bytes():
            raise RuntimeError("Unexpected service failure")
        print("Cancel, confirm, sign back in and launch Calculator: PASS")

    def file_action(self, name):
        # The first menu now carries the app name (formerly File).
        # The first row means New Folder in Files, but Save in Editor.
        self.click(72, 16)
        self.screen(name + "-menu")
        self.click(95, 53)
        self.screen(name + "-result")

    def probe_menu(self):
        self.vm.offset = 0  # the probe may connect before the dock
        self.vm.expect("[PROBE] waiting for Test > Next", 10)
        time.sleep(.4)
        self.click(112, 16)  # second column (different stride on old Glyph)
        self.screen("probe-next")
        self.click(132, 53)
        self.vm.expect("[PROBE] waiting for File > Finish", 5)
        self.file_action("probe-finish")
        self.vm.expect("[PROBE] menu round trip PASS", 5)
        self.vm.expect("[PROBE] closed", 5)
        time.sleep(.4)
        print("Probe → second column → replacement menu → close: PASS")

    def launcher(self, x, y):
        self.click(x, y)
        self.vm.expect("[APPS] connected", 6)
        time.sleep(.45)
        self.screen("applications")
        self.vm.keys(":calx", "ret")  # no match: Enter must not launch anything
        time.sleep(.3)
        self.screen("no-matches")
        self.vm.keys("backspace", "right")
        time.sleep(.3)
        self.screen("filtered")
        self.vm.keys("ret")
        self.vm.expect("[APPS] launch calendar", 5)
        self.vm.expect("[CAL] connected", 5)
        time.sleep(.5)
        self.vm.keys("esc")
        self.vm.expect("[CAL] exit", 5)
        time.sleep(.55)
        self.click(x, y)
        self.vm.expect("[APPS] connected", 6)
        self.vm.keys(":filem")  # bundle ID, not the display name "Files"
        time.sleep(.4)
        self.screen("id-match")
        self.click(324, 256)  # first result, not the original first app
        self.vm.expect("[APPS] launch filemanager", 5)
        self.vm.expect("[FILES] connected", 5)
        self.vm.keys("esc")
        self.vm.expect("[FILES] exit", 5)
        time.sleep(.45)
        print("Applications → search, empty results, keyboard and mouse launch: PASS")

    def tile_restore(self, x, y):
        """Exercise the v2 titlebar and window search; not present in 1.6.2."""
        self.drag(x + 140, y + 15, 3)
        # Compare the actual contents of the left tile, not shadows, the
        # clock, dock, cursor or animated frame controls.
        def sample(name):
            self.move(790, 75)
            frame = self.screen(name)
            return b"".join(frame[(row*1280+24)*3:(row*1280+608)*3]
                            for row in range(78, 670, 8))

        tiled = sample("tiled")
        self.click(564, 49)  # minimize, third control from right on a 640px tile
        time.sleep(.30)
        hidden = sample("minimized")
        if sum(a != b for a, b in zip(tiled, hidden)) < len(tiled)//2:
            raise RuntimeError("Expected a left tile that disappears on minimize")
        self.vm.keys("alt-spc", ":files", "ret")
        time.sleep(.65)
        restored = sample("restored")
        if sum(a != b for a, b in zip(tiled, restored)) > len(tiled)//100:
            raise RuntimeError("Restoring Files did not bring back the same tile")


def run(iso, captures, windows, probe, launcher, session=False, documents=False, glass=None):
    if captures:
        captures.mkdir(parents=True, exist_ok=True)
    print(f"{iso.name}: {iso.stat().st_size} bytes, sha256={hashlib.sha256(iso.read_bytes()).hexdigest()}")
    start = time.monotonic()
    with tempfile.TemporaryDirectory() as tmp, qemu(
            Path(tmp), "desktop", ["-cdrom", str(iso.resolve()), "-boot", "order=d"]) as vm:
        ui = Desktop(vm, captures)
        try:
            if session:
                ui.sign_in()
            for service in ("BASTION", "LUMEN", "SHELL", "DOCK"):
                vm.offset = 0  # the two independent panels can start in either order
                vm.expect(f"[{service}] " + ("greeter ready" if service == "BASTION" else "ready"))
            print(f"Greeter, compositor and both panels ready: {time.monotonic()-start:.2f}s")
            dock = {name: (int(x), int(y)) for name, x, y in re.findall(
                r"\[DOCK\] item=(\w+) idx=\d+ cx=(\d+) cy=(\d+)", vm.log.read_text(errors="replace"))}
            if probe:
                ui.probe_menu()
            vm.keys("esc")  # dismiss Welcome; older About windows stay open
            time.sleep(.45)
            desktop = ui.screen("desktop")
            if glass:
                from glass_guest import check_apps
                check_apps(ui, desktop, glass == "light")
                return
            if documents:
                from document_guest import workspace
                workspace(ui)
                return
            if session:
                ui.panels()
            if launcher:
                x, y = dock["applications"]
                ui.launcher(x - 16, y)
            # The dock logs its initial centers *before* the first task list.
            # About can add one task (-32px). Aim at the overlap of the two
            # 48px hit boxes so the same test drives both generations.
            x, y = dock["files"]
            ui.move(x - 16, y)
            launched = time.monotonic()
            ui.click(x - 16, y)
            vm.expect("[FILES] connected", 8)
            print(f"Files connected after dock interaction: {time.monotonic()-launched:.2f}s")
            time.sleep(.45)
            ui.file_action("files")
            vm.keys(":cohort", "ret")
            vm.expect("[FILES] op=mkdir path=/home/live/cohort", 5)
            print("Files menu → New Folder: PASS")

            # Older docks append Files and recenter. The pinned layout
            # reuses its launcher slot, so Editor hasn't moved.
            x, y = dock["editor"]
            ui.click(x if b"[DOCK] layout=pinned" in vm.log.read_bytes() else x - 46, y)
            vm.expect("[EDIT] connected", 8)
            time.sleep(.45)
            vm.keys(":document")
            ui.file_action("editor")
            vm.expect("[EDIT] saved /home/live/untitled.txt", 5)
            print("Editor menu → Save: PASS")
            vm.keys("esc")
            vm.expect("[EDIT] exit", 5)
            time.sleep(.40)
            if windows:
                pos = re.search(rb"\[FILES\] connected \d+x\d+ at (\d+),(\d+)", vm.log.read_bytes())
                if not pos:
                    raise RuntimeError("Missing Files window geometry")
                ui.tile_restore(int(pos[1]), int(pos[2]))
                print("Snap, minimize and restore: PASS")

            ui.file_action("refocus")
            vm.keys(":return", "ret")
            vm.expect("[FILES] op=mkdir path=/home/live/return", 5)
            print("Files after focus handoff: PASS")
            if session:
                vm.keys("esc")
                vm.expect("[FILES] exit", 5)
                time.sleep(.5)
                ui.session()
            if not probe and b"[PROBE] starting" in vm.log.read_bytes():
                raise RuntimeError("Unexpected diagnostic client on a normal desktop")
        finally:
            if captures:
                shutil.copyfile(vm.log, captures / "desktop.log")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path, help="retain serial log and PPM screenshots")
    parser.add_argument("--windows", action="store_true", help="also test v2 snap, minimize and restore")
    parser.add_argument("--probe", action="store_true", help="start with the test-only lumen-dbg menu")
    parser.add_argument("--launcher", action="store_true", help="also check searchable Applications")
    parser.add_argument("--session", action="store_true",
                        help="manual live sign-in; also test panels and lock unless using --documents")
    parser.add_argument("--documents", action="store_true",
                        help="use the Pass 07 workflow instead of the standard menu checks")
    parser.add_argument("--glass", choices=("dark", "light"),
                        help="check app materials on a clean 1280x800 live desktop")
    args = parser.parse_args()
    if args.documents and (args.windows or args.launcher or args.probe):
        parser.error("run --documents separately from --windows, --launcher and --probe")
    if args.glass and (args.windows or args.launcher or args.probe or args.documents):
        parser.error("run --glass separately from the other workflows")
    if not args.iso.is_file():
        parser.error("expected a live desktop ISO")
    try:
        run(args.iso, args.captures, args.windows, args.probe, args.launcher, args.session,
            args.documents, args.glass)
    except (RuntimeError, OSError, KeyError) as error:
        raise SystemExit(f"desktop: FAIL: {error}")
