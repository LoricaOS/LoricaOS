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
BROWSER = {"lantern", "slot keeper", "lantern-shell", "lantern-view", "WPEWebProcess",
           "WPENetworkProcess", "WPEGPUProcess"}
FAULT = re.compile(r"\[PANIC\]|\[SIG\] pid |\bOOM\b|ERROR \*\*:|Web process stopped|"
                   r"renderer or display disconnected|interactive channel closed|"
                   r"\[VIGIL-ERROR\] lantern-qa|\[LANTERN-QA\] (?:Launcher failed|Missing|Leftover|confined spawn)")


class Trace:
    """Use exec leaders, not the many fork/exit pairs for WebKit threads."""
    def __init__(self, results):
        self.results = results
        self.started = time.monotonic()
        self.live = {}
        self.samples = results["samples"]
        self.closed = 0
        self.warm = self.initial = None
        self.fault = None
        self.expected_exits = set()
        self.closing = False

    def processes(self):
        return {pid: name for pid, name in self.live.items() if name in BROWSER}

    def settled(self, record, sample):
        web = [pid for pid, name in sample["browser"].items() if name == "WPEWebProcess"]
        record["settled_sample"] = sample["sequence"]
        record["web_settled"] = web
        if len(web) != 1:
            self.results["process_failures"].append(dict(step=record["step"], web=web))
        if self.initial is None:
            self.initial = sample["free_kib"]
        # Keep the original continuous warm and post-close checks too.
        loss = self.initial - sample["free_kib"]
        record["initial_loss_kib"] = loss
        if loss > BUDGET and sample["sequence"] not in self.results["over_budget"]:
            self.results["over_budget"].append(sample["sequence"])

    def line(self, line):
        expected = self.fault == "web" and "Web process stopped" in line
        if "Fontconfig error: No writable cache directories" in line:
            self.results["font_cache_error"] = True
        if FAULT.search(line) and not expected:
            raise RuntimeError(line)
        keeper = re.search(r"\[lantern\] slot keeper pid=(\d+)", line)
        if keeper:
            # Unlike WebKit threads, this fork-only child owns a resource.
            self.live[keeper[1]] = "slot keeper"
        event = re.search(r"\[PROC\] (spawn|exec|exit) pid=(\d+) ppid=\d+ (\S+)", line)
        if event:
            action, pid, path = event.groups()
            if action == "exit":
                name = self.live.pop(pid, None)
                if (name in BROWSER - {"WPEWebProcess"} and not self.closing
                        and pid not in self.expected_exits):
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
            self.warm = self.initial = None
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
        elif action in ("reload", "recover", "restart"):
            self.vm.command("sendkey ctrl-r")

        record = dict(step=self.prefix, url=url, document=number)
        self.results["navigations"].append(record)
        record["web_before"] = [pid for pid, name in self.trace.processes().items()
                                if name == "WPEWebProcess"]
        status = 404 if url == ERROR else 200
        marker = ("[LANTERN] HTTP response 404\n" if url == ERROR else
                  f"[LANTERN] presented frame 1 document {number}\n")

        def presented():
            log = self.log[start:]
            now = time.monotonic()
            if "web_exec_ms" not in record and re.search(
                    r"\[PROC\] exec pid=\d+ ppid=\d+ \S+/WPEWebProcess\b", log):
                record["web_exec_ms"] = round((now-trigger)*1000)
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
        if action in ("cross-site", "back", "forward", "address"):
            # Allow IPC teardown after the first paint. Still collect the
            # whole baseline run if an old process survives settlement.
            self.wait(lambda: len(self.trace.samples) >= sample["sequence"] + 4,
                      "settled navigation samples")
        self.trace.settled(record, self.trace.samples[-1])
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

    def type_form(self):
        self.ui.click(580, 248)
        self.vm.keys(":lorica")
        self.visual("typed", lambda im: matches(im, 772, 240, "#16c464"))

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
            self.type_form()
            if not cycle:
                self.scroll(FORM)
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
        self.finish()

    def finish(self):
        self.wait(lambda: re.search(r"\[PROC\] exit pid=\d+ ppid=1 /bin/lantern-qa\b", self.log),
                  "broker exit")
        self.screen().save(self.work/"closed.png")
        if self.results.get("font_cache_error"):
            raise RuntimeError("Missing writable Fontconfig cache")
        if any(self.results[k] for k in ("over_budget", "process_failures", "scroll_failures")):
            raise RuntimeError("Memory, web process or scroll checks failed. See results.json")

    def fault(self, kind, key, injection, warning):
        self.prefix = kind
        start = len(self.log)
        old = self.trace.processes()
        self.trace.fault = kind
        if kind == "view":
            self.trace.expected_exits = {pid for pid, name in old.items()
                                         if name not in ("lantern", "slot keeper")}
        self.vm.keys(key)
        self.wait(lambda: f"[lantern-qa] injecting {injection}" in self.log[start:],
                  "test injection")
        self.wait(lambda: f"[LANTERN] {warning}" in self.log[start:], "visible warning", 90)
        self.visual("detected", lambda im: not any(page(im, u) for u in PAGES)
                    and im.crop((480, 365, 800, 460)).getcolors(8) is None)
        if kind == "stall":
            # Exercise an independent desktop client during the stall.
            self.vm.keys("alt-spc", ":editor", "ret")
            self.wait(lambda: "[EDIT] connected" in self.log[start:], "Editor launch")
            self.vm.keys(":stillworking", "ctrl-s")
            self.wait(lambda: "[EDIT] saved " in self.log[start:], "Editor save")
            self.screen().save(self.work/"stall-editor.png")
            self.vm.keys("alt-w")
            self.wait(lambda: re.search(r"\[PROC\] exit pid=\d+ ppid=\d+ /(?:apps/editor|bin)/editor\b",
                                        self.log[start:]), "Editor exit")
            if "web stall ended" in self.log[start:]:
                raise RuntimeError("Stall ended before user recovery")
        if kind == "view":
            self.document = 0
        self.navigate("restart" if kind == "view" else "recover", FORM,
                      (417, 184) if kind == "stall" else None)
        self.image.save(self.work/f"{kind}-recovered.png")
        if kind == "view":
            if f"[lantern] Relaunching at {FORM}" not in self.log[start:]:
                raise RuntimeError("View was not relaunched at the last URL")
            self.wait(lambda: self.trace.expected_exits.isdisjoint(self.trace.processes()),
                      "original shell, view and helper exits")
            self.trace.expected_exits.clear()
            broker = re.search(r"Aegis masked spawn pid=\d+ ", self.log)
            verify_network(broker[0] + "\n" + self.log[start:])
        elif kind == "web":
            stopped = re.search(r"injecting web exit pid=(\d+)", self.log[start:])
            if not stopped or old.get(stopped[1]) != "WPEWebProcess":
                raise RuntimeError("Missing web process identity")
            self.wait(lambda: stopped[1] not in self.trace.processes(), "dead web process exit")
        elif "web stall ended" not in self.log[start:]:
            raise RuntimeError("Missing cooperative recovery")
        self.trace.fault = None

    def recovery(self):
        self.wait(lambda: self.trace.samples, "pre-launch baseline", 90)
        self.navigate("launch", HOME)
        verify_network(self.log)
        self.navigate("cross-site", FORM, (400, 248))
        if "(snapshot) document 2 " not in self.log:
            raise RuntimeError("Missing cross-site fallback snapshot")
        self.type_form()
        self.scroll(FORM)
        self.fault("stall", "h", "web stall", "Web process unresponsive.")
        self.fault("web", "w", "web exit", "Web process stopped.")
        self.fault("view", "v", "view exit", "View stopped.")
        self.close()
        for _ in range(9):
            self.document = 0
            self.navigate("relaunch", HOME)
            verify_network(self.log.split("Launcher exited successfully")[-1])
            self.close()
        self.finish()


def check_soak(work, command, cycles, recovery=False):
    view = work/"overlay/bin/lantern-view"
    results = dict(cycles=0 if recovery else cycles, recovery=recovery, budget_kib=BUDGET, ram_mib=int(command[command.index("-m")+1]),
                   view_sha256=hashlib.sha256(view.read_bytes()).hexdigest(), navigations=[], samples=[],
                   over_budget=[], process_failures=[], scroll_failures=[], passed=False)
    try:
        with (work/"qemu.log").open("w") as stderr, machine(work, "vm", command, stderr=stderr) as (vm, _):
            soak = Soak(vm, work, results)
            try:
                if recovery:
                    soak.recovery()
                else:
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
