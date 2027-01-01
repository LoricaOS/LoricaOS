#!/usr/bin/env python3
"""Replay serial milestones through the installer's timed sign-in."""
import json
from itertools import product
from pathlib import Path
import runpy
import tempfile
from threading import Semaphore
import time
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

from qemu_guest import Guest


installer = runpy.run_path(str(Path(__file__).with_name("test-installer.py")))


class BootTimingTest(unittest.TestCase):
    def test_live_and_installed_firmware_are_independent(self):
        boot = installer["boot"]
        guest = Mock()
        with tempfile.TemporaryDirectory() as folder, patch.dict(boot.__globals__, qemu=guest):
            directory = Path(folder)
            (directory / "vars.fd").write_bytes(b"initial")
            for live, live_uefi, bios, accel in product((False, True), (False, True),
                                                        (False, True), ("tcg", "kvm")):
                with self.subTest(live=live, live_uefi=live_uefi, bios=bios, accel=accel):
                    args = SimpleNamespace(live_uefi=live_uefi, bios=bios, accel=accel,
                                           iso=directory / "test.iso", nvme4k=False, lifecycle=False)
                    boot(directory, args, live)
                    command = guest.call_args.args[2]
                    self.assertEqual(guest.call_args.kwargs["accel"], accel)
                    self.assertEqual("-cdrom" in command, live)
                    drives = [d for d in command if d.startswith("if=pflash")]
                    uefi = live_uefi if live else not bios
                    self.assertEqual(len(drives), 2 if uefi else 0)
                    if uefi:
                        name = "live-vars.fd" if live else "vars.fd"
                        self.assertTrue(drives[1].endswith("file=" + name))
                        self.assertEqual((directory / name).read_bytes(), b"initial")
                        if live:
                            (directory / name).write_bytes(b"modified by live guest")
                            self.assertEqual((directory / "vars.fd").read_bytes(), b"initial")

    def replay(self, encrypted=False, shell_first=False, firmware=True, bios=False, panels=False):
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
                                   encrypted=encrypted, journal=encrypted, bios=bios, require_panels=panels)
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
                if panels:
                    emit("[PROF] 3 ms lumen-panels")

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
                self.assertEqual(result["login_input"], result["login_submit"] - result["greeter"])
                unlock = result["unlock_submit"] - result["prompt"] if encrypted else 0
                self.assertEqual(result["greeter_excluding_input"], result["greeter"] - unlock)
                self.assertLess(result["ready"], result["desktop"])
                self.assertEqual(result["desktop"], result["dock" if encrypted else "shell"])
                self.assertEqual(result["login_to_desktop"], result["desktop"] - result["login_submit"])
                self.assertNotIn("not-in-report", json.dumps(result))
                self.assertNotIn("testpass", json.dumps(result))

    def test_missing_milestone_fails(self):
        with self.assertRaisesRegex(RuntimeError, "firmware_start_efi"):
            self.replay(firmware=False)

    def test_first_panel_presentation(self):
        result = self.replay(panels=True)
        self.assertGreaterEqual(result["panels"], result["desktop"])
        self.assertEqual(result["login_to_painted"], result["panels"] - result["login_submit"])
        self.assertEqual(result["painted_excluding_input"], result["panels"] - result["login_input"])
        both = self.replay(encrypted=True, panels=True)
        self.assertEqual(both["painted_excluding_input"],
                         both["panels"] - both["login_input"] - both["unlock_input"])

    def test_bios_needs_no_efi_event(self):
        result = self.replay(firmware=False, bios=True)
        self.assertNotIn("firmware_start_efi", result)
        self.assertGreaterEqual(result["kernel_serial"], 1000)
        self.assertEqual(result["desktop"], result["shell"])

    def test_median_thresholds(self):
        def report(*pairs):
            return dict(units="ms", clock="host monotonic", cpus=2, encrypted=True,
                        journal=False, nvme4k=False,
                        boots=[dict(greeter=g, login_to_desktop=d) for g, d in pairs])

        compare = installer["compare_boot_times"]
        before = report((100, 200), (200, 300), (150, 250))
        with self.assertRaisesRegex(ValueError, "acceleration"):
            compare(before, dict(before, accel="kvm"))
        after = report((165, 260), (100, 275), (9000, 9000))
        compare(before, after, 10)  # Exactly 10% for both, ignoring one slow run.
        with self.assertRaisesRegex(RuntimeError, "launch to greeter, login to desktop"):
            compare(before, after, 9)
        with self.assertRaisesRegex(ValueError, "encrypted"):
            compare(before, dict(after, encrypted=False))
        with self.assertRaisesRegex(ValueError, "firmware"):
            compare(before, dict(after, firmware="bios"))
        with self.assertRaisesRegex(ValueError, "shutdown"):
            compare(before, dict(after, clean_shutdown=True))
        for invalid in (report(), report((100, 200), (0, 250), (150, 300)),
                        report((100, float("nan")))):
            with self.assertRaisesRegex(ValueError, "positive millisecond"):
                compare(before, invalid)


if __name__ == "__main__":
    unittest.main()
