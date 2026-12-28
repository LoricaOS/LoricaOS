#!/usr/bin/env python3
"""Host tests for the offline guestfwd command, measurements and visual checks."""
from pathlib import Path
import ssl
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

from PIL import Image
import fixture
from soak import BUDGET, Soak, Trace, boundary, page


def fetch(directory, site, path):
    # Exercise the actual stdio relay with normal chain and hostname checks.
    context = ssl.create_default_context(cafile=str(directory/"ca.pem"))
    incoming, outgoing = ssl.MemoryBIO(), ssl.MemoryBIO()
    client = context.wrap_bio(incoming, outgoing, server_hostname=site)
    with subprocess.Popen([sys.executable, "-B", Path(fixture.__file__).resolve(), directory],
                          cwd=directory, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as server:
        try:
            while True:
                try:
                    client.do_handshake()
                    break
                except ssl.SSLWantReadError:
                    server.stdin.write(outgoing.read())
                    server.stdin.flush()
                    chunk = server.stdout.read1(16384)
                    if not chunk:
                        raise RuntimeError("TLS handshake failed")
                    incoming.write(chunk)
            client.write(f"GET {path} HTTP/1.1\r\nHost: {site}\r\n\r\n".encode())
            incoming.write(server.communicate(outgoing.read(), timeout=5)[0])
            return client.read(8192)
        finally:
            if server.poll() is None:
                server.kill()


class TestSoak(unittest.TestCase):
    def test_https(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            fixture.prepare(directory)
            for url in fixture.PAGES:
                host, path = url[8:].split("/", 1)
                data = fetch(directory, host, "/" + path)
                self.assertTrue(data.startswith(b"HTTP/1.1 200 OK"))
                self.assertIn(fixture.PAGES[url][2].encode(), data)
            self.assertIn(b"404 Not Found", fetch(directory, "birch.test", "/missing"))
            with self.assertRaises(ssl.SSLCertVerificationError):
                fetch(directory, "unknown.test", "/")

    def test_budget_and_processes(self):
        trace = Trace(dict(samples=[], over_budget=[]))
        trace.line("[LANTERN-QA] sample 1 baseline 200000 KiB")
        trace.line("[PROC] exec pid=24 ppid=15 /usr/lib/wpe/WPEWebProcess")
        trace.line("[PROC] fork pid=32 ppid=15 /usr/lib/wpe/WPEWebProcess")
        trace.line("[PROC] exit pid=32 ppid=15 /usr/lib/wpe/WPEWebProcess")
        trace.line("[LANTERN-QA] sample 2 running 100000 KiB")
        self.assertEqual(trace.samples[-1]["browser"], {"24": "WPEWebProcess"})
        trace.warm = 100000
        trace.line(f"[LANTERN-QA] sample 3 running {100000-BUDGET} KiB")
        trace.line(f"[LANTERN-QA] sample 4 running {100000-BUDGET-4} KiB")
        trace.closing = True
        trace.line("[PROC] exit pid=24 ppid=1 /usr/lib/wpe/WPEWebProcess")
        trace.line("[LANTERN-QA] sample 5 closed 110000 KiB")
        self.assertEqual(trace.results["over_budget"], [4, 5])
        self.assertEqual(trace.processes(), {})

    def test_settlement_before_warmup(self):
        trace = Trace(dict(samples=[], over_budget=[], process_failures=[]))
        trace.line("[LANTERN-QA] sample 1 baseline 3103904 KiB")
        trace.line("[PROC] exec pid=24 ppid=16 /usr/lib/wpe/WPEWebProcess")
        trace.line("[LANTERN-QA] sample 2 running 2441920 KiB")
        trace.settled(dict(step="launch"), trace.samples[-1])
        trace.line("[PROC] exec pid=55 ppid=16 /usr/lib/wpe/WPEWebProcess")
        trace.line("[LANTERN-QA] sample 3 running 1841460 KiB")
        record = dict(step="cross-site")
        trace.settled(record, trace.samples[-1])
        self.assertEqual(record["initial_loss_kib"], 600460)
        self.assertEqual(trace.results["over_budget"], [3])
        self.assertEqual(trace.results["process_failures"],
                         [dict(step="cross-site", web=["24", "55"])])
        trace.line("[PROC] exit pid=24 ppid=16 /usr/lib/wpe/WPEWebProcess")
        trace.line("[LANTERN-QA] sample 4 running 2441920 KiB")
        trace.settled(dict(step="back"), trace.samples[-1])
        self.assertEqual(len(trace.results["process_failures"]), 1)
        self.assertEqual(trace.results["over_budget"], [3])

    def test_fault_scope(self):
        trace = Trace(dict(samples=[]))
        trace.line("[lantern] slot keeper pid=15")
        self.assertEqual(trace.processes(), {"15": "slot keeper"})
        trace.fault = "web"
        trace.line("[lantern-view] Web process stopped (reason 0)")
        trace.line("[PROC] exec pid=16 ppid=14 /bin/lantern-view")
        with self.assertRaises(RuntimeError):
            trace.line("[PROC] exit pid=16 ppid=14 /bin/lantern-view")
        trace.fault = "view"
        trace.expected_exits = {"16"}
        trace.line("[PROC] exec pid=16 ppid=14 /bin/lantern-view")
        trace.line("[PROC] exit pid=16 ppid=14 /bin/lantern-view")
        with self.assertRaises(RuntimeError):
            trace.line("[LANTERN-QA] Leftover lantern.running")

    def test_missing_and_faults(self):
        for line in ("[LANTERN-QA] sample 2 running 1000 KiB", "[LANTERN-QA] Missing MemFree",
                     "[LANTERN-QA] sample 1 running 1000 KiB", "[PANIC]", "[MMAP] OOM",
                     "[lantern-view] Web process stopped (reason 0)"):
            with self.assertRaises(RuntimeError):
                Trace(dict(samples=[])).line(line)
        trace = Trace(dict(samples=[]))
        trace.line("[LANTERN-QA] sample 1 baseline 200000 KiB")
        trace.line("[PROC] exec pid=24 ppid=15 /usr/lib/wpe/WPEWebProcess")
        trace.closing = True
        with self.assertRaises(RuntimeError):
            trace.line("[LANTERN-QA] sample 2 closed 200000 KiB")

    def test_pixels(self):
        im = Image.new("RGB", (1280, 800))
        im.paste("#1255b7", (320, 210, 960, 306))
        self.assertTrue(page(im, fixture.HOME))
        self.assertFalse(page(im, fixture.FORM))
        self.assertIsNone(boundary(im))
        for y in (320, 212, 320):
            im.paste("#184868", (320, 306, 960, 210+y))
            im.paste("#ffe080", (320, 210+y, 960, 610))
            self.assertEqual(boundary(im), y)

    def test_wheel_needs_both_directions(self):
        for positions, failures in [((320, 212, 320), 0), ((320, 320, 320), 1), ((320, 212, 212), 1)]:
            results = dict(samples=[], navigations=[{}], scroll_failures=[])
            with tempfile.TemporaryDirectory() as directory, patch("soak.time.sleep"):
                vm = Mock(log=Path(directory)/"vm.log")
                run = Soak(vm, Path(directory), results)
                run.ui = Mock()
                frames = []
                for y, color in zip(positions, ("#ffffff", "#ffcc00", "#00ffff")):
                    im = Image.new("RGB", (1280, 800))
                    im.paste("#1255b7", (320, 210, 960, 306))
                    im.paste("#ffe080", (320, 210+y, 960, 610))
                    im.putpixel((860, 240), tuple(bytes.fromhex(color[1:])))
                    frames.append(im)
                run.screen = Mock(side_effect=frames)
                def once(test, description):
                    if not test():
                        raise TimeoutError(description)
                run.wait = once
                run.scroll(fixture.HOME)
                self.assertEqual(len(results["scroll_failures"]), failures)
                self.assertEqual([call.args[0] for call in vm.command.call_args_list],
                                 ["mouse_move 0 0 -1"]*2 + ["mouse_move 0 0 1"]*2)


if __name__ == "__main__":
    unittest.main()
