#!/usr/bin/env python3
"""Regression tests for false-positive soak results, without booting QEMU."""
from pathlib import Path
import runpy
import unittest
from unittest.mock import Mock, patch

soak = runpy.run_path(str(Path(__file__).with_name("test-soak.py")))
check = soak["check"]


class SoakChecks(unittest.TestCase):
    def setUp(self):
        self.fixture(600)

    def fixture(self, seconds):
        start, self.done = soak["markers"](seconds)
        lines = [*soak["READY"], start]
        self.clocks = [i // 60 for i in range(0, seconds, 28)]
        self.painted = [soak["APPS"][i % 4] for i in range(seconds // 10)]
        for i, tag in enumerate(self.painted, 1):
            lines.extend([b"[" + tag + b"] connected 400x400", b"[" + tag + b"] exit",
                          b"[STRESS] app reaped cycle=%d pid=%d" % (i, i+20)])
            fields = [b"%s=%d/0" % (name, i) for name in soak["WORKERS"]]
            lines.append(b"[STRESS] t=%ds alive " % (10*i) + b" ".join(fields))
        for pid, name in enumerate(soak["WORKERS"], 10):
            lines.append(b"[STRESS] reaped %s pid=%d completed=%d errors=0" % (name, pid, len(self.painted)))
        lines.append(self.done)
        self.data = b"\r\n".join(lines) + b"\r\n"

    def test_complete_run(self):
        self.assertEqual(check(self.data, self.clocks, self.painted), [])
        self.assertFalse(check(self.data, self.clocks, self.painted, min_cycles=len(self.painted)))
        self.assertTrue(check(self.data, self.clocks, self.painted, min_cycles=len(self.painted)+1))

    def test_terminal_frame(self):
        frame = soak["terminal_frame"]
        # A tall Terminal is flush against the panel. A shorter one is
        # centered between the panel and the reserved space for the dock.
        self.assertEqual(frame(b" 832x828 cols=100 rows=48\r\n"), (1057, 34))
        self.assertEqual(frame(b" 732x540 cols=100 rows=30\n"), (1007, 83))
        for bad in (b"", b" 832x828", b" 1280x540 cols=100 rows=30",
                    b" 0x0 cols=100 rows=30", b"\n[TERM] connected 832x828 cols=100 rows=48"):
            with self.subTest(geometry=bad), self.assertRaises(RuntimeError):
                frame(bad)

    def test_terminal_requires_visible_close_button(self):
        desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]
        ui = Mock()
        ui.check_close = desktop.check_close
        ui.vm.offset = 0
        ui.vm.log.read_bytes.return_value = b" 832x828 cols=100 rows=48\r\n"
        ui.screen.return_value = bytes(1280*800*3)
        with patch("time.sleep"), self.assertRaisesRegex(RuntimeError, "Missing close control"):
            soak["observe_client"](ui, b"TERM")
        ui.click.assert_not_called()

    def test_duration(self):
        for seconds in (120, 610, 3600):
            self.fixture(seconds)
            self.assertEqual(check(self.data, self.clocks, self.painted, seconds), [])
            self.assertTrue(check(self.data, self.clocks, self.painted))
            self.assertTrue(check(self.data + self.done, self.clocks, self.painted, seconds))
            self.assertTrue(check(self.data, [1]*len(self.clocks), self.painted, seconds))
        for seconds in (0, 119, 121, 86410):
            with self.assertRaises(ValueError):
                soak["markers"](seconds)

    def test_reject_false_success(self):
        for original, replacement in [
            (b"[DOCK] ready", b""),
            (b"[SHELL] ready", b"[SHELL] ready\n[SHELL] ready"),
            (b"cycle=2 pid=22", b"cycle=2 pid=21"),
            (b"t=300s alive", b""),
            (b"app-churn=4/0", b"app-churn=9/0"),
            (b"fork-storm=15/0", b"fork-storm=14/0"),
            (b"memfd-fork=3/0", b"memfd-fork=3/1"),
            (b"fs-churn=9/0", b""),
            (b"pipe-churn=12/0", b"pipe-churn=12/0[LUMEN-SRV] accepted fd=11\r\n"),
            (b"pipe-churn=13/0", b"pipe-churn=13/0 pipe-churn=13/1"),
            (b"[TERM] exit", b""),
            (b"[CALC] connected", b"[PROBE] connected"),
            (b"cycle=35 ", b"cycle=34 "),
            (b"reaped pipe-churn", b"FAIL pipe-churn"),
            (b"pid=12 completed=60", b"pid=12 completed=59"),
            (b"errors=0", b"errors=1"),
            (self.done, b""),
        ]:
            with self.subTest(original=original):
                self.assertIn(original, self.data)
                self.assertTrue(check(self.data.replace(original, replacement, 1),
                                      self.clocks, self.painted))
        for marker in soak["FATAL"]:
            with self.subTest(marker=marker):
                self.assertTrue(check(self.data + marker, self.clocks, self.painted))

    def test_incomplete_observations(self):
        self.assertTrue(check(b"", [], []))
        self.assertTrue(check(self.data, [0]*22, self.painted))
        self.assertTrue(check(self.data, self.clocks[:5], self.painted))
        self.assertTrue(check(self.data, self.clocks, self.painted[:-1]))

    def test_reaps_must_be_distributed_across_intervals(self):
        # All counts increase and both halves have real UI events, but the
        # first heartbeat underreports 30 already reaped cycles as one.
        lines = self.data.splitlines()
        beats = [line for line in lines if b"s alive " in line]
        rest = [line for line in lines if b"s alive " not in line]
        split = rest.index(b"[STRESS] app reaped cycle=30 pid=50") + 1
        changed = rest[:split] + beats[:30] + rest[split:-6] + beats[30:] + rest[-6:]
        issues = check(b"\n".join(changed), self.clocks, self.painted)
        self.assertTrue(any("disagrees with reaps" in issue for issue in issues))


if __name__ == "__main__":
    unittest.main()
