#!/usr/bin/env python3
"""Host checks for the fixed Qwen4 CPU comparison."""
from contextlib import redirect_stdout
from io import StringIO
import unittest

from verify_runner import LONG_PROMPT, LONG_IDS, LONG_TEXT, compare, parse


def fixture(scale=1, guest=False):
    rows = [
        "[Q4] start",
        f"[Q4] model=qwen4exp layers=40 vocab=248320 bytes=32880804352 load_ns={scale * 1000000000}",
        "[Q4] prompt n=5 ids=760,6511,314,9338,369",
        "[Q4] cpu threads=4 context=512 batch=64 steps=6 rounds=6",
    ]
    # First sample is deliberately slower. Warm total is not the sum of medians.
    for n, (first, rest) in enumerate([(900, 1000), (90, 100), (110, 200), (70, 500),
                                      (100, 700), (120, 800)]):
        rows.extend([f"[Q4] run={n} first_ns={scale * first * 1000000} rest_ns={scale * rest * 1000000} "
                     "ids=11751,13,561,6511,314,9338", "[Q4] text= Paris. The capital of France"])
    rows.append("[Q4] PASS")
    if guest:
        rows.extend(["[POWER] begin shutdown", "[POWER] all children reaped",
                     "[POWER] synced; requesting shutdown attempt=1",
                     "[cpu2 t25.5] [AEGIS] System halted."])
    return "\n".join(rows) + "\n"


class TestRunner(unittest.TestCase):
    def test_first_and_warm(self):
        linux = parse(fixture())
        self.assertEqual(linux.metrics(), (1000, 900, 5, 100, 10, 570))
        report = StringIO()
        with redirect_stdout(report):
            compare(linux, parse(fixture(2, True), guest=True))
        self.assertEqual(report.getvalue().count("50.00%"), 6)

    def test_long_workload(self):
        log = (fixture(2, True)
               .replace("prompt n=5 ids=760,6511,314,9338,369", "prompt n=14 ids=" + LONG_PROMPT)
               .replace("steps=6 ", "steps=64 ")
               .replace("ids=11751,13,561,6511,314,9338", "ids=" + LONG_IDS)
               .replace(" Paris. The capital of France", LONG_TEXT))
        self.assertEqual(len(LONG_IDS.split(",")), 64)
        capture = parse(log, True)
        self.assertEqual(capture.metrics()[4], 63)
        with self.assertRaises(ValueError):
            compare(parse(fixture()), capture)
        for bad in (log.replace("steps=64", "steps=6"),
                    log.replace(LONG_IDS, LONG_IDS.rsplit(",", 1)[0], 1),
                    log.replace("Mercury", "Venus", 1)):
            with self.assertRaises(ValueError):
                parse(bad, True)

    def test_invalid_guest(self):
        original = fixture(2, True)
        for old, new in [
            ("[Q4] start", "[Q4] FAIL"), ("layers=40", "layers=42"), ("vocab=248320", "vocab=16"),
            ("bytes=32880804352", "bytes=1"), ("load_ns=2000000000", "load_ns=0"),
            ("ids=760", "ids=761"), ("context=512", "context=1024"), ("rounds=6", "rounds=1"),
            ("run=3", "run=4"), ("first_ns=180000000", "first_ns=0"),
            ("rest_ns=2000000000", "rest_ns=0"), ("ids=11751", "ids=11750"),
            (" Paris", " Other"), ("[Q4] PASS", ""), ("[Q4] PASS", "[Q4] PASS\n[Q4] PASS"),
            ("[POWER] all children reaped", "PANIC"), ("[AEGIS] System halted.", ""),
        ]:
            with self.subTest(old=old):
                self.assertIn(old, original)
                with self.assertRaises(ValueError):
                    parse(original.replace(old, new, 1), guest=True)

    def test_replay_and_unmatched_threads(self):
        for text in (fixture(1, True), fixture(2, True).replace("threads=4", "threads=1")):
            with self.assertRaises(ValueError):
                compare(parse(fixture()), parse(text, guest=True))
        with self.assertRaises(ValueError):
            parse(fixture().replace("first_ns=900000000 rest_ns=1000000000",
                                    "first_ns=90000000 rest_ns=100000000"))


if __name__ == "__main__":
    unittest.main()
