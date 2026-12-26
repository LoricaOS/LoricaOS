#!/usr/bin/env python3
"""Exercise LoricaOS Settings on diskless QEMU media. No host display or disk."""
import argparse
from pathlib import Path
import runpy
import shutil
import tempfile
import time

from glass_reference import paper
from qemu_guest import qemu

Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]
PAGES = ("Appearance", "Desktop & Dock", "Pointer", "Terminal", "Network", "Sound & Alerts",
         "Date & Time", "Storage", "Account", "App Access", "System", "Power")
DIMENSIONS = {"800x600": "798x438", "1280x800": "864x600", "1600x900": "1062x738",
              "1920x1080": "1296x900", "1920x1200": "1494x1038", "2560x1440": "1728x1200"}


def open_settings(vm, size="1280x800"):
    vm.keys("alt-spc", ":settings", "ret")
    vm.expect("[SETTINGS] connected " + DIMENSIONS[size], 15)
    time.sleep(.6)


def run(args, work):
    width, height = map(int, args.size.split("x"))
    with qemu(work, "settings", ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]) as vm:
        def shot(name, delay=.4):
            time.sleep(delay)
            f = work / "screen.ppm"
            f.unlink(missing_ok=True)
            vm.command("screendump screen.ppm")
            magic, dimensions, depth, pixels = f.read_bytes().split(b"\n", 3)
            assert (magic, dimensions, depth) == (b"P6", f"{width} {height}".encode(), b"255")
            assert len(pixels) == width * height * 3
            if args.captures:
                shutil.copyfile(f, args.captures / (name + ".ppm"))
            return pixels

        def find(query, page):
            vm.keys("ctrl-f", ":" + query, "ret")
            vm.expect("[SETTINGS] page=" + page, 6)

        def saved():
            vm.expect("[SETTINGS] saved page=", 6)

        def pixel(frame, x, y):
            i = (y*width+x)*3
            return frame[i:i+3]

        def theme(frame, light):
            # The dock and bar are separate services, not children of Lumen.
            for x, y in ((width//2+80, 12), (width//2-208, height-67),
                         (width//2-285, height//2)):
                rgb = pixel(frame, x, y)
                assert (sum(rgb) > 385) == light, (x, y, rgb)

        vm.expect("[BASTION] greeter ready", 60)
        vm.keys(":live", "tab", ":live", "ret")
        vm.expect("[DOCK] ready", 20)
        time.sleep(.55)
        vm.keys("esc")
        vm.command("mouse_move 215 125")
        open_settings(vm, args.size)
        first = shot("appearance")
        theme(first, args.light)
        for page in PAGES[1:]:
            vm.keys("down")
            vm.expect("[SETTINGS] page=" + page, 6)
            shot(page.lower().split()[0])
            if page == "App Access":
                vm.keys("right", "right", "ret")
                shot("more-apps")
                find("permissions", page)
        if args.update_preview:
            find("updates", "System")
            original = shot("before-preview")
            vm.offset = vm.log.stat().st_size
            start = vm.offset
            vm.keys("ret")
            states = ("Pending", "Staged", "Refused", "Failed", "Restart required", "Completed")

            def system(frame):
                # Compare the System content, not wallpaper, cursor or top-bar clock.
                return b"".join(frame[(y*width+470)*3:(y*width+1030)*3] for y in range(160, 576))

            frames = set()
            for i, state in enumerate(states):
                if i == 1:
                    vm.keys("tab")
                if i:
                    vm.keys("ret")
                vm.expect("[SETTINGS] simulation: " + state, 5)
                frames.add(system(shot(f"preview-{i}")))
            vm.keys("esc")
            vm.expect("[SETTINGS] preview dismissed", 5)
            after = shot("after-preview")
            assert system(original) == system(after) and len(frames) == len(states)
            vm.keys("ret")
            vm.expect("[SETTINGS] simulation: Pending", 5)
            vm.keys("ret")  # Cancel is the default
            vm.expect("[SETTINGS] preview dismissed", 5)
            data = vm.log.read_bytes()[start:]
            assert not any(marker in data for marker in (b"[LUMEN] dispatch", b"[POWER]",
                                                          b"admin password:", b"[SETTINGS] saved",
                                                          b"/bin/herald", b"/bin/lorica-update"))
            print("PASS: six simulated update states, cancel, reopen and default dismissal")
            return
        find("shortcuts", "Desktop & Dock")
        vm.keys("ret")
        vm.expect("[SETTINGS] confirmation", 5)
        shot("shortcuts")
        vm.keys("esc")
        vm.expect("[SETTINGS] shortcuts dismissed", 5)
        find("power", "Power")
        # Power → Restart, then cancel. Never confirm a destructive operation.
        vm.keys("right", "right", "right", "ret")
        vm.expect("[LUMEN] confirm restart", 6)
        shot("confirm")
        vm.keys("esc")
        vm.expect("[LUMEN] cancelled restart", 6)
        vm.keys("ctrl-f", ":zzqq")
        shot("empty")
        vm.keys("ctrl-u", ":glass")
        shot("search")
        vm.keys("ret")
        vm.expect("[SETTINGS] page=Appearance", 6)
        # Search puts focus on the matching control without changing it.
        # Return to the navigation entry and then enter the appearance page.
        find("appearance", "Appearance")
        vm.keys("right", "right")
        if args.light:
            vm.keys("right")
        vm.keys("ret")
        saved()
        theme(shot("switched", 1.6), not args.light)
        vm.keys("esc")
        vm.expect("[SETTINGS] exit", 8)
        open_settings(vm, args.size)
        theme(shot("reopen"), not args.light)
        print(args.size, "PASS: 12 pages, search, cancel, theme, panels and reopen")
        if not args.pointer:
            return

        ui = Desktop(vm, args.captures)
        # Absolute origin of the centered 864x600 client is (208, 84).
        def click(x, y):
            ui.click(208+x, 84+y)

        def click_setting(x, y):
            click(x, y)
            saved()

        def clock_pixels(frame):
            return b"".join(frame[(i*width+536)*3:(i*width+744)*3] for i in range(4, 28))

        click_setting(510, 364)
        solid = shot("solid", 1.4)
        base = bytes(paper(not args.light))
        assert pixel(solid, 450, 198) == base
        click_setting(764, 364)
        clearer = shot("clearer", 1.4)
        assert pixel(clearer, 450, 198) != base
        click_setting(640, 364)
        click_setting(546, 280)
        shot("accent")
        # Five presets: Afterglow, Solid, Slate, Accent, Ridge.
        click_setting(785, 505)
        ridge = shot("ridge", 1.4)
        assert pixel(ridge,85,325) != pixel(ridge,1200,325)
        click_setting(660, 505)
        gradient = shot("wallpaper", 1.4)
        assert pixel(gradient, 85, 325) == pixel(gradient, 1200, 325)
        click(754, 428)
        shot("chooser")
        vm.line("/apps/calendar/icon.png")
        saved()
        custom = shot("picture", 1.6)
        assert pixel(custom, 141, 375) != pixel(gradient, 141, 375)
        click_setting(317, 502)
        shot("default-picture", 1.4)
        click(99, 320)
        vm.expect("[SETTINGS] page=Sound & Alerts", 6)
        click_setting(500, 351)
        media = shot("media", 1.5)
        ui.click(1220, 17)
        shot("quick-controls")
        ui.click(1183, 176)
        time.sleep(1.6)
        vm.keys("esc")
        time.sleep(.4)
        latest = shot("from-panel")
        # The filled track is solid accent ink, the unfilled track is
        # translucent. The identical coordinate must change, not merely
        # differ from another pixel on the gradient.
        ink = pixel(media, 650, 435)
        assert pixel(media, 800, 435) != ink and pixel(latest, 800, 435) == ink
        assert pixel(latest, 930, 435) != ink
        find("seconds", "Date & Time")
        before = shot("date")
        click_setting(790, 328)
        after = shot("seconds", 1.5)
        assert clock_pixels(before) != clock_pixels(after)
        click_setting(790, 267)
        shot("time-only", 1.5)
        find("cursor", "Terminal")
        click_setting(720, 260)
        shot("palette")
        vm.keys("esc")
        vm.expect("[SETTINGS] exit", 8)

        # Keep a real app running while changing its theme from Settings.
        vm.keys("alt-spc", ":files", "ret")
        vm.expect("[FILES] connected", 10)
        time.sleep(.6)
        open_settings(vm)
        click(690 if not args.light else 390, 145)
        saved()
        time.sleep(1.6)
        vm.keys("esc")
        vm.expect("[SETTINGS] exit", 8)
        files = shot("live-files")
        assert (sum(pixel(files, 942, 254)) > 385) == args.light
        vm.keys("esc")
        vm.expect("[FILES] exit", 8)
        vm.keys("ctrl-alt-q")
        vm.expect("[LUMEN] confirm sign-out", 6)
        vm.keys("tab", "ret")
        vm.expect("[BASTION] greeter ready", 15)
        vm.keys(":live", "tab", ":live", "ret")
        vm.expect("[DOCK] ready", 20)
        time.sleep(.55)
        vm.keys("esc")
        open_settings(vm)
        again = shot("signed-in")
        theme(again, args.light)
        assert pixel(again, 208+546, 84+272) == bytes.fromhex("9b59e0")
        print("PASS: glass, accent, wallpaper picker, media, clock, terminal, open Files and sign-in")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Assertions required")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--light", action="store_true")
    parser.add_argument("--size", default="1280x800", choices=DIMENSIONS)
    parser.add_argument("--captures", type=Path)
    parser.add_argument("--pointer", action="store_true", help="also drive standard-sized controls")
    parser.add_argument("--update-preview", action="store_true", help="test-only SETTINGS_UPDATE_PREVIEW build")
    args = parser.parse_args()
    if args.update_preview and (args.pointer or args.size != "1280x800"):
        parser.error("--update-preview requires the default size and no --pointer")
    if not args.iso.is_file() or (args.pointer and args.size != "1280x800"):
        parser.error("expected a desktop ISO; --pointer requires 1280x800")
    if args.captures:
        args.captures.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        try:
            run(args, work)
        finally:
            if args.captures and (work / "settings.log").exists():
                shutil.copyfile(work / "settings.log", args.captures / "settings.log")
