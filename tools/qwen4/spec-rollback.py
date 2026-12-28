#!/usr/bin/env python3
"""Run an independent Qwen4 correction request that must reject and roll back a draft."""
import argparse
import os
import re
import subprocess

# Prompt lookup sees the beginning of a familiar list, but the target must
# correct a bad continuation and then keep generating beyond the rollback.
PROMPT = "Incorrect: 1, 2, 3, 4, 5, 6, 7, 99, 100.\nCorrect: 1, 2, 3, 4, 5,"
STEPS = 16


def inspect(log, window):
    if log.count("[Q4] PASS") != 1 or "[Q4] FAIL" in log:
        raise ValueError("incomplete benchmark")
    rows = re.findall(r"^\[Q4\] run=(\d+) first_ns=\d+ rest_ns=\d+ ids=([\d,]+)$", log, re.M)
    if [r for r, _ in rows] != ["0", "1"] or rows[0][1] != rows[1][1]:
        raise ValueError("missing run or different output on repeat")
    ids = list(map(int, rows[0][1].split(",")))
    if len(ids) != STEPS:
        raise ValueError("incorrect prediction count")
    stats = re.findall(r"^\[SPEC\] run=(\d+) window=(\d+) calls=(\d+) proposed=(\d+) "
                       r"accepted=(\d+) rollbacks=(\d+)$", log, re.M)
    if len(stats) != (2 if window else 0):
        raise ValueError("missing or unexpected draft counters")
    for i, row in enumerate(stats):
        run, width, calls, proposed, accepted, rollbacks = map(int, row)
        if (run != i or width != window or row[1:] != stats[0][1:] or calls + accepted != STEPS - 1
                or not 0 < accepted < proposed <= calls * width or not 0 < rollbacks <= calls
                or not rollbacks <= proposed - accepted <= rollbacks * width):
            raise ValueError(f"expected accepted tokens and a rejected suffix, got {row}")
    return ids


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runner")
    parser.add_argument("model")
    args = parser.parse_args()
    outputs = []
    for window in (0, 8):
        command = [args.runner, args.model, PROMPT, str(STEPS), "4", "2", str(window)]
        result = subprocess.run(command, stdout=subprocess.PIPE, text=True,
                                env=dict(os.environ, OMP_NUM_THREADS="4", OMP_DYNAMIC="FALSE"))
        print(result.stdout, end="")
        result.check_returncode()
        try:
            outputs.append(inspect(result.stdout, window))
        except ValueError as error:
            parser.error(str(error))
    if outputs[0] != outputs[1]:
        parser.error("speculative result differs from greedy decoding")
    print("PASS greedy parity after draft rollback")


if __name__ == "__main__":
    main()
