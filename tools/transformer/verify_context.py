#!/usr/bin/env python3
"""Verify a context.c GPU boot or compare two attention or prefill paths against the same CPU run."""
import argparse
import math
from pathlib import Path
import re
from typing import NamedTuple

from storylog import (DUAL_VIDEO, EXPANDED_VIDEO, MODELS, PACKED_ARENAS, TILED_VIDEO, compute_work, decode_aux,
                      math_record, plan, program_copies, program_records, projection_grids,
                      prompt_width, prompt_work, video_bytes)


POSITIONS = (2048, 2049, 4096, 4097, 8192)
PREFIXES = (2047, 2046, 4094)
ROWS = sum(PREFIXES)
TOLERANCE = 0.005
POWER = ["[POWER] begin shutdown", "[POWER] all children reaped",
         "[POWER] synced; requesting shutdown attempt=1"]
HALT = "[AEGIS] System halted."


class Checkpoint(NamedTuple):
    winner: int
    scores: tuple
    prefill_ns: int
    step_ns: int


def checkpoint(record, position):
    fields = r" score=(\S+) probe0=(\S+) probe1=(\S+) probe2=(\S+) prefill_ns=(\d+)"
    pattern = rf"\[CONTEXT\] position={position} winner=(\d+)"
    if position % 2 == 0:
        pattern += fields
    match = re.fullmatch(pattern + r" step_ns=(\d+)", record)
    if not match:
        raise ValueError(f"expected position {position}, found {record}")
    winner, *rest, step = match.groups()
    prefill = int(rest.pop()) if rest else 0
    scores = tuple(map(float, rest))
    if (int(winner) >= 151936 or not 0 < int(step) < 2**64
            or (scores and not 0 < prefill < 2**64)):
        raise ValueError(f"invalid winner or time at position {position}")
    if scores and (not all(math.isfinite(x) and abs(x) <= 3.403e38 for x in scores)
                   or scores[0] < max(scores[1:])):
        raise ValueError(f"invalid winning logit or probes at position {position}")
    return Checkpoint(int(winner), scores, prefill, int(step))


def check_gpu(log, layers, counts, size, transfers, parallel, tensor, wide):
    dim, head = (896, 64) if layers == 24 else (1536, 128)
    body = counts["q4"]
    tiles = sum(counts.values())
    arena = video_bytes(log)
    tiled = arena in PACKED_ARENAS
    width = prompt_width(log, wide)
    physical, _ = projection_grids(layers, counts, width)
    work = prompt_work(layers, PREFIXES, physical, width=width, tensor=tensor)
    grids = work.batches * body + 5 * tiles
    row = (dim + head) * 4
    norms = (dim + 1) * 4 * (2 * layers + 1)
    biases = (dim + 4 * head) * 4 * layers
    pre_aux = work.auxiliary
    step_aux = 5 * decode_aux(layers, tiled)
    dispatch = program_records(layers, counts, arena) if wide else []
    dispatch.extend(work.dispatch)
    compute = []
    if parallel:
        # Flash handles the whole prefix. The earlier kernel also counted
        # each prompt row with at least 256 visible keys as a split query.
        split_rows = len(POSITIONS) if wide else POSITIONS[-1] - 255
        pre_aux += layers * (split_rows - len(POSITIONS))
        step_aux += layers * len(POSITIONS)
        dispatch.append(f"[NV-GSP] attention split_rows={split_rows} merge_grids={layers*split_rows}")
    # Three startup grids, all projections, attention and elementwise work,
    # plus two reduction grids per GPU-selected token.
    issued = grids + pre_aux + step_aux + 4
    if wide:
        actual = compute_work(layers, counts, width, work.batches, 5, 2, tiled=tiled, split_scores=3, split_picks=2)
        issued = actual.grids
        compute.append(actual.record)

    def chunks(n):
        return (n + 49151) // 49152

    # Code transfers and one guarded score template. Each of five
    # score steps reads back either all logits or a single guarded winner.
    reads = chunks(151936 * 4 + 8)
    copies = (program_copies(arena) if wide else 3) + transfers + reads + chunks(norms) + chunks(biases) + 5 + 3 * reads + 2
    fences = copies + 10 + work.fences
    copies += work.copies
    q8 = f" q8_0={5*counts['q8']}" if layers == 24 else ""
    expected = [
        "[NV-GSP] inference ready",
        f"[CONTEXT] layers={layers} context=8192 backend=gpu",
        f"[NV-GSP] inference completed={body} q4={body} fp32=0 q4k=0 q6k=0",
        "[STORY] PASS",
        *POWER,
        "[NV-GSP] live stop requested",
        *dispatch,
        f"[NV-GSP] prefill batches={work.batches} rows={ROWS} projections={work.batches*body} "
        f"auxiliary={pre_aux} input={ROWS*row}",
        "[NV-GSP] selection steps=2 grids=4 readback=32",
        f"[NV-GSP] decoder steps=5 sequences=1 auxiliary={step_aux} input={5*row} "
        f"logits={3*151936*4} norms={norms} biases={biases}",
        f"[NV-GSP] inference drained completed={grids} q4={(work.batches+5)*body} fp32=0 q4k=0 "
        f"q6k={5*counts['q6k']} uploads={tiles} bytes={size} hits={grids} releases=1{q8}",
        f"[NV-GSP] live drained bursts=0 issued={copies} retired={copies} fences={fences} bytes=0",
        "[NV-GSP] channel teardown verified",
        *compute,
        math_record(issued, body if tiled else 0),
        "[NV-GSP] channel teardown verified",
        "[NV-GSP] native copy teardown verified",
        "[NV-GSP] RM cycle verified",
        "[NV-GSP] unload acknowledged",
        "[NV-GSP] shutdown complete, RISC-V halted CPUCTL=00000410",
        HALT,
    ]
    if not re.search(r"^login:", log, re.M):
        raise ValueError("missing login prompt")
    events = re.findall(r"(?:\[NV-GSP\] (?:inference |programs |tiled |compute batches=|tmma |flash |attention |"
                        r"prefill |selection |decoder |live stop |"
                        r"live drained |math drained |channel teardown |native copy teardown |RM cycle |"
                        r"persistent firmware fault|unload |shutdown )|\[POWER\] (?:begin |all |synced;)"
                        r"|\[CONTEXT\] layers=|\[STORY\] |\[AEGIS\] System halted).*", log)
    for i, event in enumerate(expected):
        if i >= len(events) or events[i] != event:
            raise ValueError(f"expected {event}, found {events[i] if i < len(events) else 'EOF'}")
    if len(events) != len(expected):
        raise ValueError("unexpected records after halt")
    return work.batches


def guest(log):
    return any(marker in log for marker in ("[BOOT]", "login:", "[POWER]", "[AEGIS]"))


def parse(log, backend, parallel=None, tensor=False, wide=False):
    records = re.findall(r"\[(?:CONTEXT|STORY)\] .*", log)
    if "PANIC" in log or len(records) != 8 or records[-1] != "[STORY] PASS":
        raise ValueError(f"incomplete, duplicate or failed {backend} context run")
    header = re.fullmatch(rf"\[CONTEXT\] layers=(24|28) context=8192 backend={backend}", records[0])
    if not header:
        raise ValueError(f"unexpected {backend} header {records[0]}")
    layers = int(header[1])
    gpu = backend == "gpu"
    if not gpu and guest(log):
        events = re.findall(r"(?:\[STORY\] |\[POWER\] (?:begin |all |synced;)|\[AEGIS\] System halted).*", log)
        if not re.search(r"^login:", log, re.M) or events != ["[STORY] PASS", *POWER, HALT]:
            raise ValueError("missing CPU guest login or clean halt")
    if gpu:
        counts, size, transfers = plan(layers, True, aligned_q8=prompt_width(log, wide) == 512)
        if parallel is None:
            parallel = tensor or wide or "[NV-GSP] attention " in log
        batches = check_gpu(log, layers, counts, size, transfers, parallel, tensor, wide)
    summary = (f"[CONTEXT] limit=8192 batches={batches if gpu else 0} rows={ROWS} "
               f"scores={3 if gpu else 5} selected={2 if gpu else 0} "
               f"uploads={sum(counts.values()) if gpu else 0} bytes={size if gpu else 0}")
    if records[-2] != summary:
        raise ValueError(f"expected {summary}, found {records[-2]}")
    return layers, [checkpoint(line, pos) for line, pos in zip(records[1:-2], POSITIONS)]


def verify(layers, cpu, gpu_log, parallel=None, tensor=False, wide=False):
    gpu_layers, gpu = parse(gpu_log, "gpu", parallel, tensor, wide)
    if gpu_layers != layers:
        raise ValueError("CPU and GPU used different model sizes")
    errors = []
    for pos, ref, got in zip(POSITIONS, cpu, gpu):
        if got.winner != ref.winner:
            raise ValueError(f"position {pos} CPU winner {ref.winner}, GPU winner {got.winner}")
        for label, a, b in zip(("score", "probe0", "probe1", "probe2"), ref.scores, got.scores):
            errors.append((abs(a-b), pos, label, a, b))
    peak, pos, label, a, b = max(errors)
    rms = math.sqrt(sum(e[0]**2 for e in errors) / len(errors))
    if peak > TOLERANCE:
        raise ValueError(f"position {pos} {label} CPU {a}, GPU {b}, max abs error {peak:.8g} "
                         f"exceeds {TOLERANCE}, RMS error {rms:.8g}")
    return gpu, peak, rms


def report(layers, where, cpu, before, after, tensor, width):
    """Ratios use sums of unrounded durations, including for uneven prefix lengths."""
    change = f"{width}-row flash prefill" if width > 8 else "Tensor Core prefill" if tensor else "parallel attention"
    print(f"{MODELS[layers]} | {where} CPU reference | GPU before and after {change}")
    print("The first GPU prefix includes the weight upload.")
    print("Select rows use GPU token selection. The CPU reference always returns scores.")
    print("Work (ms)                 CPU       Before        After   Before/after  CPU/after")

    def row(label, ref, old, new):
        print(f"{label:19} {ref/1e6:10.2f} {old/1e6:12.2f} {new/1e6:12.2f} "
              f"{old/new:10.2f}× {ref/new:10.2f}×")

    runs = (cpu, before, after)
    lengths = iter(PREFIXES)
    for pos, steps in zip(POSITIONS, zip(*runs)):
        if steps[0].scores:
            count = next(lengths)
            row(f"Prefix {pos-count}–{pos-1}", *(s.prefill_ns for s in steps))
        kind = "Scores" if steps[0].scores else "Select"
        row(f"{kind} {pos}", *(s.step_ns for s in steps))
    prefix = [sum(s.prefill_ns for s in run) for run in runs]
    checkpoints = [sum(s.step_ns for s in run) for run in runs]
    row("All prefix rows", *prefix)
    row("All checkpoints", *checkpoints)
    row("All timed work", *(p + c for p, c in zip(prefix, checkpoints)))
    print(f"{ROWS} prefix rows | GPU throughput {ROWS*1e9/prefix[1]:.2f} → {ROWS*1e9/prefix[2]:.2f} rows/s")


def compare(cpu_log, gpu_log, after_log=None, *, tensor=False, wide=False):
    layers, cpu = parse(cpu_log, "cpu")
    where = "guest" if guest(cpu_log) else "host"
    width = prompt_width(after_log if after_log is not None else gpu_log, wide)
    if after_log is not None:
        # Require each comparison to start from the preceding implementation.
        if video_bytes(after_log) in (EXPANDED_VIDEO, DUAL_VIDEO):
            if video_bytes(gpu_log) != TILED_VIDEO:
                raise ValueError("expected a tiled Q4_0 baseline before FP16 weights")
        elif video_bytes(after_log) == TILED_VIDEO:
            if video_bytes(gpu_log) != 1568 << 20:
                raise ValueError("expected a 512-row flash baseline without tiled weights")
        elif width == 512 and prompt_width(gpu_log, True) != 64:
            raise ValueError("expected a 64-row flash baseline")
        before, old_peak, old_rms = verify(layers, cpu, gpu_log, parallel=tensor or wide,
                                          tensor=wide, wide=width == 512)
        after, new_peak, new_rms = verify(layers, cpu, after_log, parallel=True, tensor=tensor, wide=wide)
        report(layers, where, cpu, before, after, tensor, width)
        if tensor or wide:
            print(f"RMS errors against CPU {old_rms:.8g} → {new_rms:.8g}, absolute limit {TOLERANCE}")
            print_tensor_counts(layers, width)
        print(f"PASS both 8192-position GPU runs match 5 CPU winners and 12 logits, "
              f"max abs errors {old_peak:.8g} and {new_peak:.8g}, 2 selections, release and halt per run")
        return
    gpu, peak, rms = verify(layers, cpu, gpu_log, tensor=tensor, wide=wide)
    if tensor or wide:
        print_tensor_counts(layers, width)
        print(f"RMS error against CPU {rms:.8g}, absolute limit {TOLERANCE}")
    print("Position   Winner   CPU/GPU prefix (ms)       CPU/GPU step (ms)")
    for pos, ref, got in zip(POSITIONS, cpu, gpu):
        times = f"{ref.prefill_ns/1e6:9.2f} / {got.prefill_ns/1e6:9.2f}" if ref.scores else "-"
        print(f"{pos:8} {ref.winner:8}   {times:24} {ref.step_ns/1e6:8.2f} / {got.step_ns/1e6:8.2f}")
    cp, gp = (sum(step.prefill_ns for step in run) / 1e9 for run in (cpu, gpu))
    print(f"{ROWS} prefix rows across three intervals, {where} CPU {cp:.3f} s, guest GPU {gp:.3f} s")
    print(f"PASS {layers} layers, 8192 positions, 5 winners, 12 logits, "
          f"max abs error {peak:.8g}, 2 GPU selections, release and halt")


def print_tensor_counts(layers, width):
    counts, _, _ = plan(layers, True)
    body, _ = projection_grids(layers, counts, width)
    tails = [n % width for n in PREFIXES]
    batches = sum(n // width for n in PREFIXES) + sum(n >= 8 for n in tails)
    tail_rows = sum(n for n in tails if n < 8)
    print(f"Tensor Core prefill {batches} batches, {ROWS-tail_rows} rows, "
          f"{body*batches} grids and {tail_rows} FP32 tail rows")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--tensor", action="store_true",
                      help="require Tensor Core prefill, optionally compared to a parallel-attention FP32 baseline")
    mode.add_argument("--wide", action="store_true",
                      help="require flash prefill, optionally compare consecutive generations through tiled 512-row prefill")
    parser.add_argument("cpu", type=Path, help="host CPU log or CPU guest serial log including shutdown")
    parser.add_argument("gpu", type=Path, help="GPU guest serial log or the baseline for comparison")
    parser.add_argument("after", type=Path, nargs="?", help="parallel attention or Tensor Core serial log")
    args = parser.parse_args()
    try:
        compare(args.cpu.read_text(errors="replace"), args.gpu.read_text(errors="replace"),
                args.after.read_text(errors="replace") if args.after else None, tensor=args.tensor, wide=args.wide)
    except (ValueError, OSError) as error:
        parser.error(str(error))
