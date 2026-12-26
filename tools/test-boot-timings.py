#!/usr/bin/env python3
"""Replay serial milestones through the installer's timed sign-in."""
import json
from pathlib import Path
import runpy
import tempfile
from threading import Semaphore
import time
from types import SimpleNamespace
import unittest

from qemu_guest import Guest


installer = runpy.run_path(str(Path(__file__).with_name("test-installer.py")))


class BootTimingTest(unittest.TestCase):
    def replay(self, encrypted=False, shell_first=False, firmware=True):
        with tempfile.TemporaryDirectory() as folder:
            log = Path(folder) / "installed.log"
            samples = Semaphore(0)

            def read_bytes():
                data = log.read_bytes()
                if b"[LUMEN] ready" in data:
                    samples.release()
                return data

            vm = Guest(None, SimpleNamespace(read_bytes=read_bytes), 42,
                       started=time.monotonic() - 1)
            args = SimpleNamespace(desktop=True, captures=None, session=False, cpus=2,
                                   encrypted=encrypted, journal=encrypted)
            log.write_text(("BdsDxe: starting Boot0001\n" if firmware else "") +
                           "[SERIAL] OK: COM1\n")

            def emit(text):
                with log.open("a") as f:
                    print(text, file=f)

            def greeter():
                emit("[SMP] OK: 2 CPUs online\n[BOOT] kernel init: 999999 ms\n"
                     "[PROF] 999999 ms vigil-enter\n[PROF] 999999 ms services-spawned\n"
                     "[BASTION] greeter ready")

            if encrypted:
                emit("Unlock LoricaOS root:")
            else:
                emit("[EXT2] OK: mounted vblk0p1")
                greeter()

            def keys(*codes):
                if codes[-1] != "ret":
                    return
                if b"greeter ready" not in log.read_bytes():
                    emit("[CRYPT] OK: encrypted root unlocked\n[EXT3] OK: mounted cryptroot")
                    greeter()
                    return
                emit("[PROF] 1 ms lumen-enter\n[PROF] 2 ms lumen-wallpaper\n[LUMEN] ready")
                first, last = ("SHELL", "DOCK") if shell_first else ("DOCK", "SHELL")
                emit(f"[{first}] ready")
                # Require sampling during input handling. Two reads ensure
                # the first timestamp has been recorded before we continue.
                for _ in range(2):
                    self.assertTrue(samples.acquire(timeout=2))
                emit(f"[{last}] ready")

            vm.keys = keys
            try:
                return installer["timed_sign_in"](vm, args, "vblk0", "not-in-report")
            finally:
                self.assertEqual(vm.poll_interval, .15)

    def test_both_panel_orders_and_unlock(self):
        for encrypted in (False, True):
            with self.subTest(encrypted=encrypted):
                result = self.replay(encrypted=encrypted, shell_first=encrypted)
                self.assertGreaterEqual(result["firmware_start_efi"], 1000)
                self.assertLess(result["kernel"], 999999)
                self.assertEqual("unlock_submit" in result, encrypted)
                self.assertEqual("unlock_to_greeter" in result, encrypted)
                self.assertLess(result["ready"], result["desktop"])
                self.assertEqual(result["desktop"], result["dock" if encrypted else "shell"])
                self.assertEqual(result["login_to_desktop"], result["desktop"] - result["login_submit"])
                self.assertNotIn("not-in-report", json.dumps(result))
                self.assertNotIn("testpass", json.dumps(result))

    def test_missing_milestone_fails(self):
        with self.assertRaisesRegex(RuntimeError, "firmware_start_efi"):
            self.replay(firmware=False)

    def test_median_thresholds(self):
        def report(*pairs):
            return dict(units="ms", clock="host monotonic", cpus=2, encrypted=True,
                        journal=False, nvme4k=False,
                        boots=[dict(greeter=g, login_to_desktop=d) for g, d in pairs])

        compare = installer["compare_boot_times"]
        before = report((100, 200), (200, 300), (150, 250))
        after = report((165, 260), (100, 275), (9000, 9000))
        compare(before, after, 10)  # Exactly 10% for both, ignoring one slow run.
        with self.assertRaisesRegex(RuntimeError, "launch to greeter, login to desktop"):
            compare(before, after, 9)
        with self.assertRaisesRegex(ValueError, "encrypted"):
            compare(before, dict(after, encrypted=False))
        for invalid in (report(), report((100, 200), (0, 250), (150, 300)),
                        report((100, float("nan")))):
            with self.assertRaisesRegex(ValueError, "positive millisecond"):
                compare(before, invalid)


if __name__ == "__main__":
    unittest.main()
