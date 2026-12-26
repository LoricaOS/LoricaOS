"""Check material pixels in real 1280x800 guests, not just in host renders."""
import re
import time

from glass_reference import backdrop, canvas, material, paper


def check_apps(ui, desktop, light):
    vm = ui.vm
    body = 51 if light else 58
    title = (255, 255, 255) if light else (37, 46, 69)
    surface = (251, 252, 254) if light else (23, 25, 35)

    def check(frame, name, x, y, expected):
        i = (y*1280+x)*3
        actual = tuple(frame[i:i+3])
        if actual != expected:
            raise RuntimeError(f"{name} ({x},{y}): got {actual}, expected {expected}")

    # Open one app at a time over exactly the same wallpaper. The dock
    # and pointer are outside the sampled areas. The last two entries use
    # the idle player and default terminal scheme, not arbitrary user data.
    for name, tag, w, h in (
            ("run", "RUN", 460, 164), ("files", "FILES", 640, 480),
            ("settings", "SETTINGS", 864, 600), ("editor", "EDIT", 640, 460),
            ("calculator", "CALC", 400, 540), ("calendar", "CAL", 784, 486),
            ("sysmon", "SYSMON", 860, 600), ("tunes", "TUNES", 632, 326),
            ("netman", "NETMAN", 748, 542), ("images", "IMG", 900, 600),
            ("video", "VIDEO", 960, 600), ("terminal", "TERM", None, None)):
        ui.move(730, 359)
        ui.move(1200, 657)
        if tag == "RUN":
            vm.keys("ctrl-alt-r")
        else:
            vm.keys("alt-spc", ":" + name, "ret")
        vm.expect(f"[{tag}] " + ("idle" if tag == "VIDEO" else "connected"), 15)
        time.sleep(.7)
        if tag == "CALC":
            vm.keys(":128", "shift-8", ":24", "ret")
        if tag == "TERM":
            # The terminal sizes its client from the active Mono face. Use
            # the geometry of this launch for both sampling and closing it.
            geometry = re.match(rb" (\d+)x(\d+) cols=(\d+) rows=(\d+)", vm.log.read_bytes()[vm.offset:])
            if not geometry:
                raise RuntimeError("Missing Terminal client geometry")
            w, h, cols, rows = map(int, geometry.groups())
            if not (400 <= w <= 1278 and 300 <= h <= 638 and cols == 100 and rows > 0):
                raise RuntimeError(f"Unexpected Terminal geometry: {geometry.group()!r}")
            vm.line("pwd")
        time.sleep(.35)
        frame = ui.screen(name)
        x, y = (1280-w-2)//2, 34 + max(0, (800-34-96-h-32)//2)
        blur = backdrop(desktop, 1280, (x, y, w+2, h+32))
        for i in range(x+w//2, x+w-96, 11):
            check(frame, name, i, y+13, material(title, body+12, blur(i, y+13)))
        # Inspect the top edge of the client. Terminal has a darker base.
        for i in range(x+w//2, x+w-12, 17):
            under = blur(i, y+31)
            if tag in ("FILES", "EDIT", "CALC", "RUN", "SETTINGS", "NETMAN", "SYSMON",
                       "IMG", "TUNES", "VIDEO", "CAL"):
                expected = canvas(light, under)
            else:
                base = (10, 10, 20) if tag == "TERM" and not light else surface
                expected = material(base, body, under)
            check(frame, name, i, y+31, expected)
        if tag == "EDIT":
            # Below the tab strip and highlighted current line, test the
            # opaque paper, not the active-row selection tint.
            for j in range(y+181, y+h-24, 17):
                check(frame, name, x+w//2, j, paper(light))
        if tag == "FILES":
            rail = (229, 236, 248) if light else (12, 18, 36)
            for j in range(y+55, y+h, 19):
                check(frame, name, x+5, j, material(rail, 67 if light else 76, blur(x+5, j)))
        ui.click(x+w-15, y+15)
        vm.expect(f"[{tag}] exit", 10)
        time.sleep(.4)
        print(f"{name}: PASS (glass title and client)")
