#!/usr/bin/env python3
"""Check the six default Qwen4-35B-A3B Q4_K_M CPU requests and compare times."""
import argparse
from pathlib import Path
import re
from statistics import median
from typing import NamedTuple


# From the native llama.cpp a5377922 run, independent of the guest build.
PROMPT = "760,6511,314,9338,369"
IDS = "11751,13,561,6511,314,9338"
TEXT = " Paris. The capital of France"
LONG_PROMPT = "760,31784,314,279,12570,1785,11,303,1906,494,279,7806,11,513"
LONG_IDS = (
    "25,42120,11,47334,11,8964,11,20403,11,48017,11,47503,11,76925,"
    "350,11,321,76879,13,61806,1754,11247,369,17763,4222,310,381,3955,"
    "11,1092,369,279,18356,421,264,25766,11543,11247,369,2892,20403,466,"
    "47503,30,271,1206,10724,279,18356,314,25460,2892,20403,466,47503,494,"
    "279,12570,1785,11,567,958,279,27882"
)
LONG_TEXT = (
    ': Mercury, Venus, Earth, Mars, Jupiter, Saturn, Uranus, and Neptune. Assuming each planet '
    'is equally likely to be selected, what is the probability that a randomly chosen planet is'
    ' either Mars or Saturn?\\x0a\\x0aTo calculate the probability of selecting either Mars or '
    'Saturn from the solar system, we use the classical')
SHUTDOWN = ["[POWER] begin shutdown", "[POWER] all children reaped",
            "[POWER] synced; requesting shutdown attempt=1", "[AEGIS] System halted."]


class Capture(NamedTuple):
    threads: int
    load_ns: int
    samples: list
    steps: int

    def metrics(self):
        cold, *warm = self.samples
        work = (self.steps - 1) * 1e9
        return (self.load_ns / 1e6, cold[0] / 1e6, work / cold[1],
                median(a / 1e6 for a, _ in warm), median(work / b for _, b in warm),
                median((a + b) / 1e6 for a, b in warm))


def parse(log, guest=False):
    events = re.findall(r"(?:\[Q4\] |\[POWER\] (?:begin |all |synced;)|\[AEGIS\] System halted).*", log)
    if "PANIC" in log or log.count("[Q4]") != 17:
        raise ValueError("incomplete, duplicated or failed benchmark")
    if guest and events[17:] != SHUTDOWN:
        raise ValueError("missing clean guest shutdown after benchmark")
    if not guest and len(events) != 17:
        raise ValueError("expected a Linux log")
    if events[0] != "[Q4] start" or events[16] != "[Q4] PASS":
        raise ValueError("missing start or successful teardown")
    model = re.fullmatch(r"\[Q4\] model=qwen4exp layers=40 vocab=248320 bytes=32880804352 load_ns=(\d+)", events[1])
    if not model or not 0 < int(model[1]) < 2**64:
        raise ValueError("incorrect model or load time")
    if events[2] == f"[Q4] prompt n=5 ids={PROMPT}":
        steps, expected_ids, expected_text = 6, IDS, TEXT
    elif events[2] == f"[Q4] prompt n=14 ids={LONG_PROMPT}":
        steps, expected_ids, expected_text = 64, LONG_IDS, LONG_TEXT
    else:
        raise ValueError("prompt mismatch")
    profile = re.fullmatch(rf"\[Q4\] cpu threads=(\d+) context=512 batch=64 steps={steps} rounds=6", events[3])
    if not profile or not 1 <= int(profile[1]) <= 64:
        raise ValueError("incorrect benchmark configuration")
    samples = []
    for i in range(6):
        run = re.fullmatch(rf"\[Q4\] run={i} first_ns=(\d+) rest_ns=(\d+) ids={expected_ids}", events[4 + 2*i])
        if not run or events[5 + 2*i] != f"[Q4] text={expected_text}":
            raise ValueError(f"incorrect sequence, IDs or text on run {i}")
        sample = tuple(map(int, run.groups()))
        if sample in samples or min(sample) <= 0 or sum(sample) >= 2**64:
            raise ValueError(f"invalid or duplicate timings on run {i}")
        samples.append(sample)
    return Capture(int(profile[1]), int(model[1]), samples, steps)


def compare(linux, guest=None):
    if guest:
        if linux.steps != guest.steps:
            raise ValueError("workloads differ")
        if linux.threads != guest.threads:
            raise ValueError("CPU thread counts differ")
        if set(linux.samples).intersection(guest.samples):
            raise ValueError("repeated timings across logs")
    print(f"Qwen4-35B-A3B Q4_K_M | {linux.threads} CPU threads | first request and median of five warm requests")
    print(f"{'Metric':26s} {'Linux':>11s}" + (f" {'LoricaOS':>11s} {'Speed':>9s}" if guest else ""))
    labels = ["Model load (ms)", "Initial first token (ms)", "Initial generation (tok/s)",
              "Warm first token (ms)", "Warm generation (tok/s)", f"Warm {linux.steps} predictions (ms)"]
    values = guest.metrics() if guest else None
    for i, (name, ref) in enumerate(zip(labels, linux.metrics())):
        row = f"{name:26s} {ref:11.3f}"
        if values:
            actual = values[i]
            speed = actual / ref if i in (2, 4) else ref / actual
            row += f" {actual:11.3f} {speed:9.2%}"
        print(row)
    print(f"PASS {6*linux.steps} expected predictions per log" + (" and clean guest shutdown" if guest else ""))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linux", type=Path)
    parser.add_argument("guest", type=Path, nargs="?")
    args = parser.parse_args()
    try:
        compare(parse(args.linux.read_text()),
                parse(args.guest.read_text(errors="replace"), guest=True) if args.guest else None)
    except (ValueError, OSError) as error:
        parser.error(str(error))
