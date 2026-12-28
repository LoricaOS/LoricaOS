#!/usr/bin/env python3
"""Verify a single LoricaOS compute ISO serial capture, including the login prompt."""
import argparse
from itertools import zip_longest
from pathlib import Path
import re


BACKENDS = ("scalar", "avx2", "avx512")
# The ISO emits timings and exact hashes for its fixed 128x512x512 workload.
BENCH = {"fp32": "9140edc5", "q4": "5d067dc5"}


def expected(backends, weights, bench):
    yield f"auto={backends[-1]}"
    for backend in backends:
        for threads in (1, 4):
            run = f"backend={backend} threads={threads}"
            if weights:
                yield f"stories15M {run} outputs=16"
            yield f"checked {run} hash=4acc80ec"
            if bench:
                for op, digest in BENCH.items():
                    yield f"bench {backend} {threads} {op} ns=[1-9][0-9]* hash={digest}"
    for backend in backends:
        yield f"q4-tail backend={backend} products=1445"
    for backend in backends:
        yield f"q8-tail backend={backend} products=1445"
    for backend in backends:
        yield f"quant backend={backend} products=90"
    for backend in backends:
        yield f"fp32-guard backend={backend} products=144"
    yield f"PASS best={backends[-1]}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--expect", choices=BACKENDS, required=True)
    parser.add_argument("--weights", action="store_true", help="require Stories15M projection checks")
    parser.add_argument("--bench", action="store_true", help="require timed FP32 and Q4_0 products")
    args = parser.parse_args()
    log = args.log.read_text(errors="replace")
    if not re.search(r"(?m)^login:(?: |$)", log):
        parser.error("missing login prompt")

    # Other services may prefix a line. Compare a whole ordered run so a
    # failure, duplicate backend or partial second boot cannot fill a gap.
    records = [line.partition("[COMPUTE]")[2].strip()
               for line in log.splitlines() if "[COMPUTE]" in line]
    backends = BACKENDS[:BACKENDS.index(args.expect) + 1]
    weights = args.weights or any(r.startswith("stories15M ") for r in records)
    bench = args.bench or any(r.startswith("bench ") for r in records)
    for want, got in zip_longest(expected(backends, weights, bench), records):
        if want is None or got is None or not re.fullmatch(want, got):
            parser.error(f"expected {want or 'end of run'}, got {got or 'end of log'}")
    print(f"Verified {len(records)} compute records, best={args.expect}, login reached")


if __name__ == "__main__":
    main()
