"""Offline, single-guest Lantern regression and soak on the 1280x800 desktop."""
import hashlib
import json
from pathlib import Path
import re
import runpy
import sys
import time

from PIL import Image
from browser import verify_network
from fixture import HOME, FORM, NOTES, ERROR, PAGES

TOOLS = Path(__file__).resolve().parents[3]/"tools"
sys.path.insert(0, str(TOOLS))
from qemu_guest import machine

Desktop = runpy.run_path(str(TOOLS/"test-desktop.py"))["Desktop"]
BUDGET = 64 * 1024  # KiB
BROWSER = {"lantern", "lantern-shell", "lantern-view", "WPEWebProcess",
           "WPENetworkProcess", "WPEGPUProcess"}
FAULT = re.compile(r"\[PANIC\]|\[SIG\] pid |\bOOM\b|ERROR \*\*:|Web process stopped|"
                   r"renderer or display disconnected|interactive channel closed|"
                   r"\[VIGIL-ERROR\] lantern-qa|\[LANTERN-QA\] (?:Launcher failed|Missing|confined spawn)")


class Trace:
    """Use exec leaders, not the many fork/exit pairs for WebKit threads."""
    def __init__(self, results):
        self.results = results
        self.started = time.monotonic()
        self.live = {}
        self.samples = results["samples"]
        self.closed = 0
        self.warm = None
        self.closing = False

    def processes(self):
        return {pid: name for pid, name in self.live.items() if name in BROWSER}

    def line(self, line):
        if FAULT.search(line):
            raise RuntimeError(line)
        event = re.search(r"\[PROC\] (spawn|exec|exit) pid=(\d+) ppid=\d+ (\S+)", line)
        if event:
            action, pid, path = event.groups()
            if action == "exit":
                name = self.live.pop(pid, None)
                if name in BROWSER - {"WPEWebProcess"} and not self.closing:
                    raise RuntimeError("Unexpected process exit: " + line)
            else:
                self.live[pid] = Path(path).name
        signal = re.search(r"\[SIGNAL\] pid=(\d+) .*killed by signal (\d+)", line)
        if signal and (signal[2] != "9" or signal[1] in self.processes()):
            raise RuntimeError(line)
        if "[LANTERN-QA] sample " not in line:
            return
        match = re.search(r"\[LANTERN-QA\] sample (\d+) (\w+) (\d+) KiB$", line)
        if not match or int(match[1]) != len(self.samples)+1 or not int(match[3]):
            raise RuntimeError("Missing or invalid memory sample: " + line)
        phase, free = match[2], int(match[3])
        if (phase == "baseline") != (not self.samples) or (phase == "baseline" and self.processes()):
            raise RuntimeError("Invalid baseline: " + line)
        sample = dict(sequence=int(match[1]), phase=phase, free_kib=free,
                      observed_s=round(time.monotonic()-self.started, 3),
                      process_count=len(self.live), browser=self.processes())
        self.samples.append(sample)
        if phase == "closed":
            if not self.closing or sample["browser"]:
                raise RuntimeError(f"Unexpected processes after close: {sample}")
            self.closed += 1
            self.closing = False
            self.warm = None
            sample["loss_kib"] = self.samples[0]["free_kib"] - free
        elif phase == "running" and self.warm is not None and not self.closing:
            sample["loss_kib"] = self.warm - free
        if sample.get("loss_kib", 0) > BUDGET:
            # Finish collecting timings and post-close evidence even if the
            # original build is already over budget.
            self.results["over_budget"].append(sample["sequence"])


def matches(image, x, y, color):
    rgb = bytes.fromhex(color[1:])
    return all(abs(a-b) <= 3 for a, b in zip(image.getpixel((x, y)), rgb))


def page(image, url, left=320, top=210):
    # Only JavaScript paints this strip. Keep clear of text and pointer.
    return all(matches(image, left+x, top+12, PAGES[url][1]) for x in (25, 275, 570))


def boundary(image):
    # Read the actual moving document, outside the fixed JS status bar.
    return next((y for y in range(96, 400) if matches(image, 820, 210+y, "#ffe080")), None)


class Soak:
    def __init__(self, vm, work, results):
        self.vm, self.work, self.results = vm, work, results
        self.ui = Desktop(vm, None)
        self.trace = Trace(results)
        self.offset = self.document = 0
        self.log = ""
        self.image = None
        self.prefix = "startup"

    def poll(self):
        if self.vm._process.poll() is not None:
            raise RuntimeError("QEMU exited")
        with self.vm.log.open("rb") as log:
            log.seek(self.offset)
            data = log.read()
        complete = data[:data.rfind(b"\n")+1]
        self.offset += len(complete)
        text = complete.decode(errors="replace").replace("\r", "")
        self.log += text
        for line in text.splitlines():
            self.trace.line(line)

    def wait(self, test, description, seconds=30):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            self.poll()
            if test():
                return
            time.sleep(.05)
        raise TimeoutError(f"{self.prefix}: timed out waiting for {description}")

    def screen(self):
        return Image.frombytes("RGB", (1280, 800), self.ui.screen())

    def visual(self, name, test):
        def check():
            self.image = self.screen()
            if test(self.image):
                return True
            time.sleep(.25)
        self.wait(check, name)
        # Keep all short-run captures and the most recent long-run step.
        path = f"{self.prefix}-{name}" if self.document <= 21 else "latest"
        self.image.save(self.work/f"{path}.png")

    def navigate(self, action, url, target=None):
        self.document += 1
        number = self.document
        self.prefix = f"{len(self.results['navigations'])+1:04d}-{action}"
        self.poll()
        start = len(self.log)
        if target:
            self.ui.move(*target)
            self.vm.command("mouse_button 1")
            time.sleep(.12)
        elif action == "address":
            self.vm.keys("ctrl-l", ":atlas", "dot", ":test", "slash")
        elif action in ("launch", "relaunch"):
            # The broker can start the second launcher in the same serial
            # read as the closed sample. Include that tail in the new run.
            start = max(0, self.log.rfind("[LANTERN-QA] Launcher exited successfully"))
        trigger = time.monotonic()
        if target:
            self.vm.command("mouse_button 0")
        elif action == "address":
            self.vm.command("sendkey ret")
        elif action == "reload":
            self.vm.command("sendkey ctrl-r")

        record = dict(step=self.prefix, url=url, document=number)
        self.results["navigations"].append(record)
        status = 404 if url == ERROR else 200
        marker = ("[LANTERN] HTTP response 404\n" if url == ERROR else
                  f"[LANTERN] presented frame 1 document {number}\n")

        def presented():
            log = self.log[start:]
            now = time.monotonic()
            if "[lantern-view] load event 0 " in log:
                record.setdefault("load_start_ms", round((now-trigger)*1000))
            if marker in log and "load_start_ms" in record:
                elapsed = round((now-trigger)*1000)
                if url != ERROR:
                    record.setdefault("load_to_frame_ms", elapsed-record["load_start_ms"])
                    record.setdefault("trigger_to_frame_ms", elapsed)
                else:
                    record.setdefault("load_to_error_ms", elapsed-record["load_start_ms"])
                return f"[lantern-view] load finished (status {status}) {url}\n" in log
            error = re.search(r"\[LANTERN\] (?:Error|HTTP response).*", log)
            if error:
                raise RuntimeError(error[0])

        self.wait(presented, f"{url} status {status} and presentation", 180)
        if url == ERROR:
            self.visual("error", lambda im: not any(page(im, u) for u in PAGES)
                        and im.crop((480, 365, 800, 460)).getcolors(8) is None)
        else:
            self.visual("page", lambda im: page(im, url))
        count = len(self.trace.samples)
        self.wait(lambda: len(self.trace.samples) > count, "fresh guest memory sample")
        sample = self.trace.samples[-1]
        if sample["phase"] != "running" or not {
                "lantern", "lantern-shell", "lantern-view", "WPENetworkProcess",
                "WPEWebProcess"}.issubset(sample["browser"].values()):
            raise RuntimeError(f"Incomplete running sample: {sample}")
        record["sample"] = sample["sequence"]
        print(record, sample["free_kib"], "KiB free", flush=True)

    def scroll(self, url):
        self.ui.move(610, 420)
        self.visual("before", lambda im: page(im, url) and boundary(im) == 320)
        positions = {"before": 320}
        self.results["navigations"][-1]["scroll"] = positions
        for direction, dz, color in (("down", -1, "#ffcc00"), ("up", 1, "#00ffff")):
            for _ in range(2):
                self.vm.command(f"mouse_move 0 0 {dz}")
                time.sleep(.18)
            def moved(im):
                y = boundary(im)
                positions[direction] = dict(boundary=y, wheel=matches(im, 860, 240, color))
                return (page(im, url) and positions[direction]["wheel"] and
                        y is not None and (y <= 296 if dz < 0 else y == 320))
            try:
                self.visual(direction, moved)
            except TimeoutError as exc:
                # Keep measuring the unfixed baseline, but never pass it.
                if self.image is not None:
                    self.image.save(self.work/f"{self.prefix}-{direction}.png")
                self.results["scroll_failures"].append(str(exc))

    def resize(self):
        for key, left, top in (("alt-3", 0, 116), ("alt-0", 320, 210)):
            start = len(self.log)
            self.vm.keys(key)
            def resized():
                match = re.search(r"\[LANTERN\] presented viewport (\d+)x(\d+) generation (\d+)",
                                  self.log[start:])
                if not match:
                    return False
                width, height, generation = map(int, match.groups())
                self.results["navigations"][-1][key] = [width, height, generation]
                if key == "alt-3":
                    return width > 1200 and height > 400
                return (width, height) == (640, 400)
            self.wait(resized, f"resize {key}")
            self.visual(key, lambda im: page(im, FORM, left, top))

    def close(self):
        start = len(self.log)
        closed = self.trace.closed
        self.trace.closing = True
        self.vm.keys("alt-w")
        self.wait(lambda: self.trace.closed > closed, "settled post-close sample", 90)
        if "[LANTERN-QA] Launcher exited successfully" not in self.log[start:]:
            raise RuntimeError("Missing clean launcher exit")

    def run(self, cycles):
        self.wait(lambda: self.trace.samples, "pre-launch baseline", 90)
        self.navigate("launch", HOME)
        verify_network(self.log)
        for cycle in range(cycles):
            if not cycle:
                self.scroll(HOME)
            self.navigate("cross-site", FORM, (400, 248))
            if not cycle:
                self.scroll(FORM)
            self.navigate("back", HOME, (345, 184))
            self.navigate("forward", FORM, (381, 184))
            self.ui.click(580, 248)
            self.vm.keys(":lorica")
            self.visual("typed", lambda im: matches(im, 772, 240, "#16c464"))
            self.navigate("reload", FORM)
            self.visual("reset", lambda im: matches(im, 772, 240, "#444444"))
            self.resize()
            self.navigate("link", NOTES, (400, 248))
            self.navigate("missing", ERROR, (400, 248))
            self.navigate("address", HOME)
            self.navigate("reload", HOME)
            self.navigate("cross-site", FORM, (400, 248))
            self.navigate("back", HOME, (345, 184))
            if not cycle:
                self.trace.warm = self.trace.samples[-1]["free_kib"]
                self.results["warm_sample"] = len(self.trace.samples)
        verify_network(self.log)
        self.close()
        self.document = 0
        self.navigate("relaunch", HOME)
        verify_network(self.log.split("Launcher exited successfully")[-1])
        self.close()
        self.wait(lambda: re.search(r"\[PROC\] exit pid=\d+ ppid=1 /bin/lantern-qa\b", self.log),
                  "broker exit")
        self.screen().save(self.work/"closed.png")
        if self.results["over_budget"] or self.results["scroll_failures"]:
            raise RuntimeError("Memory or scroll checks failed. See results.json")


def check_soak(work, command, cycles):
    view = work/"overlay/bin/lantern-view"
    results = dict(cycles=cycles, budget_kib=BUDGET, ram_mib=int(command[command.index("-m")+1]),
                   view_sha256=hashlib.sha256(view.read_bytes()).hexdigest(), navigations=[], samples=[],
                   over_budget=[], scroll_failures=[], passed=False)
    try:
        with (work/"qemu.log").open("w") as stderr, machine(work, "vm", command, stderr=stderr) as (vm, _):
            soak = Soak(vm, work, results)
            try:
                soak.run(cycles)
            except BaseException:
                try:
                    soak.screen().save(work/"failure.png")
                except Exception as error:
                    results["capture_error"] = str(error)
                    if soak.image is not None:
                        soak.image.save(work/"last-screen.png")
                raise
        results["passed"] = True
    except BaseException as error:
        results["error"] = f"{type(error).__name__}: {error}"
        raise
    finally:
        (work/"results.json").write_text(json.dumps(results, indent=2) + "\n")
