#!/usr/bin/env python3
"""Exercise the HDA checks against Alpenglow decoded by the in-tree Glyph."""
from pathlib import Path
import runpy
import struct
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import wave


ROOT = Path(__file__).resolve().parents[1]
installer = runpy.run_path(str(ROOT / "tools/test-installer.py"))
verify = installer["verify_startup_chime"]
GREETER = b"[BASTION] greeter ready\n"
DESKTOP = b"[LUMEN] ready\n"
QUEUED = b"[BASTION] startup chime queued\n"


class StartupChimeTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        audio = ROOT / "user/lib/glyph/audio"
        with tempfile.TemporaryDirectory() as folder:
            decoder = Path(folder) / "decode"
            subprocess.run(["cc", "-O2", "-I", audio, audio / "audio.c", "-x", "c", "-",
                            "-o", decoder], input=b"""
                #include <audio.h>
                int main(void) { return audio_play_file(1, "rootfs-desktop/usr/share/startup.mp3"); }
                """, check=True)
            cls.pcm = subprocess.check_output([decoder], cwd=ROOT)

    def test_both_reveals_and_tcg_dropout(self):
        verify(self.pcm, GREETER + QUEUED + DESKTOP, False)
        # 100 ms of initial silence, then a 50 ms gap in captured PCM.
        partial = bytes(19200) + self.pcm[:60000] + self.pcm[69600:]
        verify(partial, GREETER + DESKTOP + QUEUED, True)

    def test_wrong_or_missing_cue(self):
        for pcm in (bytes(len(self.pcm)), self.pcm[:192000], self.pcm * 2,
                    self.pcm[48000:96000] * 18, self.pcm[::-1]):
            with self.subTest(size=len(pcm)), self.assertRaises(AssertionError):
                verify(pcm, GREETER + QUEUED, False)

    def test_bad_stereo(self):
        for mono in (True, False):
            pcm = b"".join(struct.pack("<hh", left, left if mono else 0)
                           for left, _ in struct.iter_unpack("<hh", self.pcm))
            with self.subTest(mono=mono), self.assertRaisesRegex(AssertionError, "stereo"):
                verify(pcm, GREETER + QUEUED, False)

    def test_marker_and_order(self):
        for log in (GREETER, GREETER + QUEUED, GREETER + QUEUED + DESKTOP, DESKTOP + QUEUED * 2):
            with self.subTest(log=log), self.assertRaises(AssertionError):
                verify(self.pcm, log, True)

    def test_live_capture_separates_setup(self):
        with tempfile.TemporaryDirectory() as folder:
            captures = Path(folder)
            source = captures / "qemu.wav"
            with wave.open(str(source), "wb") as out:
                out.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
                out.writeframes(self.pcm)
            # A live QEMU file can have zero size fields and only the
            # start of the next frame visible when the test takes a copy.
            with source.open("r+b") as f:
                f.seek(4)
                f.write(bytes(4))
                f.seek(40)
                f.write(bytes(4))
                f.seek(0, 2)
                f.write(b"ne")
            chime = installer["save_audio"](source, captures, "startup-live.wav")
            with source.open("ab") as f:
                f.write(b"xt" + b"next" * 4799)
            installer["save_audio"](source, captures, skip=len(chime))
            for name, expected in (("startup-live", self.pcm), ("installer", b"next" * 4800)):
                with wave.open(str(captures / (name + ".wav")), "rb") as data:
                    self.assertEqual(data.readframes(data.getnframes()), expected)

    def test_reject_wrong_format(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "qemu.wav"
            path.write_bytes(b"RIFF")
            with self.assertRaisesRegex(AssertionError, "header"):
                installer["save_audio"](path, None)
            with wave.open(str(path), "wb") as out:
                out.setparams((2, 2, 44100, 0, "NONE", "not compressed"))
                out.writeframes(self.pcm)
            with self.assertRaisesRegex(AssertionError, "48 kHz"):
                installer["save_audio"](path, None)

    def test_setup_audio_waits_for_drain_without_requiring_a_chime(self):
        wait = installer["wait_for_startup"]
        with tempfile.TemporaryDirectory() as folder:
            vm = SimpleNamespace(log=Path(folder) / "live.log")
            path = vm.log.parent / "installer.wav"
            args = SimpleNamespace(audio=True, startup_chime=False)
            clock = SimpleNamespace(now=0)
            clock.monotonic = lambda: clock.now

            def advance(seconds):
                clock.now += seconds
                # A partial frame should be counted only once it is complete.
                if .75 <= clock.now < .95:
                    with path.open("ab") as out:
                        out.write(struct.pack("<h", 300))

            clock.sleep = advance
            with patch.dict(wait.__globals__, time=clock):
                path.write_bytes(bytes(44))
                self.assertEqual(wait(vm, args), 4)
                self.assertGreaterEqual(clock.now, 1.89)
                path.write_bytes(bytes(44))
                self.assertEqual(wait(vm, args), 0)


if __name__ == "__main__":
    unittest.main()
