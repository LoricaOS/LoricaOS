#!/usr/bin/env python3
"""Check the two-process Qwen chat fixture and native GPU teardown."""
import argparse
from pathlib import Path
import re

from storylog import (PACKED_ARENAS, compute_work, decode_aux, math_record, plan, program_copies,
                      program_records, projection_grids, prompt_width, prompt_work, video_bytes)


# (label, response, KV positions retained, new prefix rows, scored rows)
TURNS = [
    ("first", "OK", 0, 37, 2),
    ("recall", "mango", 39, 24, 3),
    ("fresh", "memory", 0, 43, 2),
    ("limited", "OK", 0, 37, 1),
    ("after-limit", "mango", 38, 25, 3),
    ("reconnect", "memory", 0, 43, 2),
    ("cli-first", "OK", 0, 37, 2),
    ("cli-recall", "mango", 39, 24, 3),
]


def verify(log, require_tmma=False, wide=False):
    if "PANIC" in log or re.findall(r"\[STORY\] (.*)", log) != ["PASS"]:
        raise ValueError("expected a successful chat client")
    if not re.search(r"^login:", log, re.M):
        raise ValueError("missing login")
    records = re.findall(r"\[(?:STORYD|CHAT)\] .*", log)
    header = re.search(r"\[STORYD\] ready backend=gpu context=8192 layers=(24|28)$", log, re.M)
    wide = wide or "[NV-GSP] flash " in log
    if wide and not header:
        raise ValueError("missing 8192-context GPU service")
    layers = int(header[1]) if header else 24
    large = layers == 28
    fresh = "word" if large else "memory"
    arena = video_bytes(log)
    tiled = arena in PACKED_ARENAS
    width = prompt_width(log, wide)
    counts, size, chunks = plan(layers, True, aligned_q8=width == 512)
    tiles = sum(counts.values())
    expected = [header[0] if header else "[STORYD] ready backend=gpu context=2048"]
    timings = []
    rows = steps = sequences = 0
    for label, text, cached, prefix, scored in TURNS:
        if label in ("fresh", "limited"):
            expected.append("[CHAT] reset reply=")
        groups = (prefix + width - 1) // width
        start = label == "first"
        expected.append(f"[STORYD] cached={cached} prefix={prefix} scored={scored} batches={groups} "
                        f"uploads={tiles if start else 0} bytes={size if start else 0}")
        if label != "reconnect" and not label.startswith("cli-"):
            if label == "fresh":
                text = fresh
            expected.append(f"[CHAT] {label} reply={text}")
        rows += prefix
        steps += scored
        sequences += cached == 0
    expected.append(f"[CHAT] cli replies={fresh},OK,mango")
    expected.append("[STORYD] stopped")
    for i, row in enumerate(records):
        match = re.search(r" prefill_ns=(\d+) first_ns=(\d+)$", row)
        if match:
            prefill, first = map(int, match.groups())
            if not 0 < prefill < first:
                raise ValueError(f"invalid timing {row}")
            timings.append(first / 1e6)
            records[i] = row[:match.start()]
    if records != expected or len(timings) != len(TURNS):
        raise ValueError(f"unexpected service transcript {records}")

    body = counts["q4"]
    physical, _ = projection_grids(layers, counts, width)
    work = prompt_work(layers, [turn[3] for turn in TURNS], physical, width=width,
                       tensor=require_tmma or "[NV-GSP] tmma " in log)
    batches = work.batches
    grids = body * batches + tiles * steps
    dim, head = (1536, 128) if large else (896, 64)
    stride = 4 * (dim + head)
    norms = (dim + 1) * (2*layers + 1) * 4
    biases = layers * (dim + 4*head) * 4
    dispatch = (program_records(layers, counts, arena) if wide else []) + work.dispatch
    compute = []
    if wide:
        actual = compute_work(layers, counts, width, batches, steps, steps, tiled=tiled)
        compute.append(actual.record)
        if tiled:
            compute.append(math_record(actual.grids, body))
    reads = (151936 * 4 + 8 + 49151) // 49152
    copies = (program_copies(arena) if wide else 3 if header else 2) + reads + chunks
    copies += sequences * ((norms + 49151) // 49152 + (biases + 49151) // 49152)
    copies += steps * (2 if header else 1 + reads)
    fences = copies + work.fences + 2 * steps
    copies += work.copies
    selected = [f"[NV-GSP] selection steps={steps} grids={2*steps} readback={16*steps}"] if header else []
    q8 = "" if large else f" q8_0={steps*counts['q8']}"
    teardown = [
        *dispatch,
        f"[NV-GSP] prefill batches={batches} rows={rows} projections={body*batches} "
        f"auxiliary={work.auxiliary} input={rows*stride}",
        *selected,
        f"[NV-GSP] decoder steps={steps} sequences={sequences} auxiliary={steps*decode_aux(layers, tiled)} "
        f"input={steps*stride} logits={0 if header else steps*151936*4} norms={sequences*norms} "
        f"biases={sequences*biases}",
        f"[NV-GSP] inference drained completed={grids} q4={body*(steps+batches)} fp32=0 "
        f"q4k=0 q6k={steps*counts['q6k']} uploads={tiles} bytes={size} hits={grids} releases=1{q8}",
        f"[NV-GSP] live drained bursts=0 issued={copies} retired={copies} fences={fences} bytes=0",
        *compute,
    ]
    ring = r"|math drained " if tiled else ""
    observed = re.findall(r"\[NV-GSP\] (?:programs |tiled |tmma |flash |attention |prefill |selection |"
                          rf"decoder |inference drained |live drained |compute batches={ring}).*", log)
    if observed != teardown:
        raise ValueError(f"unexpected GPU dispatch, expected {teardown}")
    markers = [
        "[NV-GSP] inference ready", expected[0], "[STORY] PASS", "[STORYD] stopped",
        *teardown, "[NV-GSP] shutdown complete, RISC-V halted", "[AEGIS] System halted.",
    ]
    if not re.search(r"\[POWER\] reaped storyd pid=\d+ status=0$", log, re.M):
        raise ValueError("service failed to exit cleanly")
    at = 0
    for marker in markers:
        index = log.find(marker if marker.endswith("RISC-V halted") else marker + "\n", at)
        if index < 0:
            raise ValueError(f"missing or out of order {marker}")
        at = index + len(marker)
    return timings, fresh


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tmma", action="store_true", help="require Tensor Core grids for all full batches")
    parser.add_argument("--wide", action="store_true", help="require 64- or 512-row Tensor Core and flash prefill")
    parser.add_argument("serial", type=Path)
    args = parser.parse_args()
    try:
        times, fresh = verify(args.serial.read_text(errors="replace"), args.tmma, args.wide)
    except ValueError as error:
        parser.error(str(error))
    for turn, ms in zip(TURNS, times):
        reply = fresh if turn[1] == "memory" else turn[1]
        print(f"{turn[0]:<12} {reply:<8} first token {ms:7.2f} ms")
    print("PASS two connections, five sequences, one weight upload and clean release")
