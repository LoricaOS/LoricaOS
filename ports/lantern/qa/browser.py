"""Single-guest Lantern browser checks on the 1280x800 Stride desktop."""
import re
import time

START = "https://example.com/"
FORM = "https://httpbin.org/forms/post"


def viewport(path):
    fmt, size, depth, data = path.read_bytes().split(b"\n", 3)
    if (fmt, size, depth, len(data)) != (b"P6", b"1280 800", b"255", 1280*800*3):
        raise RuntimeError(f"Unexpected display geometry in {path}")
    # Exclude the border, scrollbar and compositor corners.
    return [data[3*(1280*y+332):3*(1280*y+948)] for y in range(210, 610)]


def verify_network(log):
    broker = re.search(r"Aegis masked spawn pid=(\d+) ", log)
    view = re.search(r"exec pid=(\d+) ppid=(\d+) /bin/lantern-view\b", log)
    if (not broker or not view or view[2] != broker[1]
            or "Aegis baseline verified (5 capabilities)" not in log):
        raise RuntimeError("Missing confined view")
    network = re.findall(rf"exec pid=(\d+) ppid={view[1]} /usr/lib/[^\n]+/WPENetworkProcess\b", log)
    web = re.findall(rf"exec pid=(\d+) ppid={view[1]} /usr/lib/[^\n]+/WPEWebProcess\b", log)
    if not network or not web or set(web).intersection(network):
        raise RuntimeError("Missing distinct WebKit helpers")
    for marker in ("GSocketClient: TCP connection successful", "GTlsBackendGnutls"):
        pids = re.findall(r"\([^():]+:(\d+)\): GLib-GIO-DEBUG: [^\n]*" + re.escape(marker), log)
        # Other GLib processes can also initialize TLS locally. The
        # connections themselves must all come from the network helper.
        if (not set(pids).intersection(network) or
                ("TCP" in marker and not set(pids).issubset(network))):
            raise RuntimeError(f"Cannot attribute {marker} to WPENetworkProcess")
    if re.search(r"exec pid=.* /\S*/?curl\b|served lantern://|WPE snapshot 640x400 ready", log):
        raise RuntimeError("Unexpected fixture or external fetcher")
    return network + web


def form_labels(original, current, minimum_shift):
    # Match ink-bearing rows in the left-hand labels at a translated Y
    # position. Ignore the pointer, the fields and the overlay scrollbar.
    left = [row[:360] for row in original]
    right = [row[:360] for row in current]
    return any(sum(a == b and min(a) < 120 for a, b in zip(left[dy:], right)) >= 25
               for dy in range(minimum_shift, 210))


def verify_input(work):
    before, typed, after = [viewport(work / (name + ".ppm")) for name in ("form", "typed", "scrolled")]
    # Inside the first field, excluding the outline and cursor. Check the
    # extent of the new glyphs so even a blinking caret cannot pass.
    def ink(rows):
        return sum(any(row[3*x] < 140 for row in rows[21:37]) for x in range(138, 210))
    if ink(before) > 3 or ink(typed) < 45:
        raise RuntimeError("Expected visible typing in the blank customer-name field")
    if typed == after or not form_labels(typed, after, 24):
        raise RuntimeError("No measurable upward movement of the form after scrolling")


def verify_history(work):
    first = viewport(work / "shot.ppm")
    back = viewport(work / "back.ppm")
    if sum(a == b for a, b in zip(first, back)) < 350:
        raise RuntimeError("Back did not restore the initial page")
    if not form_labels(viewport(work / "form.ppm"), viewport(work / "forward.ppm"), 0):
        raise RuntimeError("Forward did not restore the form")


def verify_recovery(work):
    # The two Example Domain hosts currently serve the same document.
    first = viewport(work / "shot.ppm")
    error = viewport(work / "error.ppm")
    if sum(a == b for a, b in zip(first, error)) > 50:
        raise RuntimeError("The DNS failure left stale contents visible")
    for name in ("recovered", "reload"):
        rows = viewport(work / (name + ".ppm"))
        if sum(a == b for a, b in zip(first, rows)) < 350:
            raise RuntimeError(f"Missing Example Domain contents in {name}")


def check_browser(vm, work, exercise, recovery):
    serial = work / "vm.log"

    def logs(stopped=False):
        data = serial.read_text(errors="replace")
        errors = re.findall(r"\[LANTERN\] Error[^\n]*", data)
        if recovery:
            errors = [e for e in errors if "resolving" not in e or "lorica.invalid" not in e]
        if errors or (not stopped and vm.poll() is not None) or any(tag in data for tag in (
                "[PANIC]", "[SIG] pid ", "[MMAP] OOM", "ERROR **:", "Web process stopped",
                "renderer or display disconnected", "[LANTERN] HTTP response",
                "[VIGIL-ERROR] lantern-qa", "[LANTERN-QA] Launcher failed")):
            raise RuntimeError(f"Browser stopped or reported an error. See {serial}")
        return data

    def wait_for(test, message, seconds=90):
        until = time.monotonic() + seconds
        while time.monotonic() < until:
            if test(logs()):
                return
            time.sleep(.2)
        raise RuntimeError(f"Timed out waiting for {message}. See {serial}")

    def monitor(cmd, delay=.18):
        vm.stdin.write((cmd + "\n").encode("ascii"))
        vm.stdin.flush()
        time.sleep(delay)

    def click(dx, dy):
        monitor(f"mouse_move {dx} {dy}")
        monitor("mouse_button 1")
        monitor("mouse_button 0")

    def shot(name):
        path = work / (name + ".ppm")
        monitor("screendump " + path.name)
        wait_for(lambda _: path.exists() and path.stat().st_size > 1280*800*3, name, 8)
        return viewport(path)

    def example(name):
        # The translations are inserted by a script. LOAD_FINISHED can
        # precede the paint containing them by several seconds in TCG.
        deadline = time.monotonic() + 20
        while True:
            rows = shot(name)
            if sum(min(row[150:-150]) < 150 for row in rows[240:]) >= 20:
                return rows
            if time.monotonic() >= deadline:
                raise RuntimeError(f"Missing script-rendered content in {name}")
            time.sleep(.5)

    def navigate(url):
        monitor("sendkey ctrl-l")
        for c in url.removeprefix("https://") + "\n":
            key = {".": "dot", "/": "slash", "\n": "ret"}.get(c, c)
            monitor("sendkey " + key + " 50", .14)

    def document(number, url):
        marker = f"[LANTERN] presented frame 1 document {number}\n"
        def loaded(log):
            # Failed navigations also consume a document number. Count
            # starts, then require a successful finish for this document.
            loads = log.split("[lantern-view] load event 0 ")
            if len(loads) <= number or marker not in loads[number]:
                return False
            match = re.search(r"\[lantern-view\] load finished \(status 2\d\d\) (https://\S+)", loads[number])
            return match and (url is None or match[1] == url)
        wait_for(loaded, url or "first HTTPS document")
        time.sleep(2)

    document(1, START if exercise or recovery else None)
    verify_network(logs())
    if not exercise and not recovery:
        monitor("mouse_move 310 160", 1)
    first = example("shot") if recovery or exercise else shot("shot")
    if len(set(first)) < 15:
        raise RuntimeError("Blank first document")
    if recovery:
        navigate("lorica.invalid")
        wait_for(lambda s: re.search(r"\[LANTERN\] Error resolving .*lorica\.invalid", s),
                 "expected DNS error")
        time.sleep(1)
        shot("error")
        navigate("example.org")
        document(3, "https://example.org/")
        example("recovered")
        monitor("sendkey ctrl-r")
        document(4, "https://example.org/")
        example("reload")
        verify_recovery(work)
        click(203, -172)
    if exercise:
        navigate(FORM)
        document(2, FORM)
        if shot("form") == first:
            raise RuntimeError("Stale pixels on cross-site navigation")
        click(-55, -108)
        for key in ("shift-l", "o", "r", "i", "c", "a", "shift-o", "shift-s"):
            monitor("sendkey " + key + " 50", .15)
        time.sleep(1.5)
        shot("typed")
        monitor("mouse_move 0 95")
        monitor("mouse_move 0 0 -1")
        monitor("mouse_move 0 0 -1")
        time.sleep(4)
        shot("scrolled")
        verify_input(work)
        click(-142, -131)
        document(3, START)
        example("back")
        click(24, 0)
        document(4, FORM)
        shot("forward")
        verify_history(work)
        for event in ("button down", "button up", "key down", "key up", "wheel"):
            if "[lantern-view] " + event not in logs():
                raise RuntimeError(f"No WebKit {event} event")
        verify_network(logs())
        click(376, -28)
    if exercise or recovery:
        helpers = verify_network(logs())
        wait_for(lambda s: "[LANTERN-QA] Launcher exited successfully" in s
                 and re.search(r"exit pid=\d+ ppid=1 /bin/lantern-qa\b", s),
                 "window and launcher shutdown", 30)
        # The launcher may exit before the GLib helpers finish tearing
        # down their IPC connections. Keep the guest alive until they exit.
        wait_for(lambda s: all(f"[PROC] exit pid={pid} " in s for pid in helpers),
                 "WebKit helper shutdown", 30)
    vm.communicate(b"quit\n", timeout=10)
    verify_network(logs(stopped=True))
