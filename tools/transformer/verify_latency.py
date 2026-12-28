#!/usr/bin/env python3
"""Compare Qwen time-to-first-token guests with 8, 64 or 512 prompt rows."""
import argparse
from hashlib import sha256
from pathlib import Path
import re
from statistics import median

from storylog import (MODELS, PACKED_ARENAS, compute_work, decode_aux, math_record, plan, program_copies,
                      program_records, projection_grids, prompt_width, prompt_work, video_bytes)

REQUESTS = (("cold", 2247), ("short", 36), ("short", 36), ("short", 36),
            ("warm", 2247), ("limit", 8192))


def dispatch(layers, width, *, arena=0):
    tiled = arena in PACKED_ARENAS
    wide = width > 8
    dim, head = (896, 64) if layers == 24 else (1536, 128)
    counts, size, transfers = plan(layers, True, aligned_q8=width == 512)
    tiles, body = sum(counts.values()), counts["q4"]
    lengths = [n-1 for _, n in REQUESTS]
    physical, _ = projection_grids(layers, counts, width)
    work = prompt_work(layers, lengths, physical, width=width, tensor=True)
    batches, rows = work.batches, sum(lengths)
    sequences = len(lengths)
    steps = (sequences-1)*32+1
    long_steps = 2*32+1
    split = 0 if wide else sum(max(0, n-255) for n in lengths)
    pre_aux = work.auxiliary + split*layers
    aux = steps*decode_aux(layers, tiled) + long_steps*layers
    stride = 4*(dim+head)
    norms = 4*(dim+1)*(2*layers+1)
    biases = 4*layers*(dim+4*head)
    copies = (program_copies(arena) if wide else 3) + transfers + 13 + 2*steps
    copies += sequences * ((norms+49151)//49152 + (biases+49151)//49152)
    fences = copies + 2*steps + work.fences
    copies += work.copies
    total = body*batches + steps*tiles
    grids = total + pre_aux + aux + 2*steps
    q8 = f" q8_0={steps*counts['q8']}" if layers == 24 else ""
    split += long_steps
    records = [
        "[NV-GSP] live stop requested",
        *(program_records(layers, counts, arena) if wide else []), *work.dispatch,
        f"[NV-GSP] attention split_rows={split} merge_grids={split*layers}",
        f"[NV-GSP] prefill batches={batches} rows={rows} projections={body*batches} "
        f"auxiliary={pre_aux} input={rows*stride}",
        f"[NV-GSP] selection steps={steps} grids={2*steps} readback={16*steps}",
        f"[NV-GSP] decoder steps={steps} sequences={sequences} auxiliary={aux} input={steps*stride} "
        f"logits=0 norms={sequences*norms} biases={sequences*biases}",
        f"[NV-GSP] inference drained completed={total} q4={body*(steps+batches)} fp32=0 "
        f"q4k=0 q6k={steps*counts['q6k']} uploads={tiles} bytes={size} hits={total} releases=1{q8}",
        f"[NV-GSP] live drained bursts=0 issued={copies} retired={copies} fences={fences} bytes=0",
        "[NV-GSP] channel teardown verified",
    ]
    if wide:
        compute = compute_work(layers, counts, width, batches, steps, steps, tiled=tiled, split_picks=long_steps)
        grids = compute.grids
        records.append(compute.record)
    records += [math_record(grids, body if tiled else 0),
                "[NV-GSP] channel teardown verified"]
    return records


def capture_driver(path):
    log = path.read_text(errors="replace")
    lines = re.findall(r"\[TTFT\] (.*)", log)
    header = re.fullmatch(r"layers=(24|28) batch=(8|64|512)", lines[0] if lines else "")
    width = prompt_width(log, "[NV-GSP] flash " in log)
    arena = video_bytes(log)
    if (not header or int(header[2]) != width or len(lines) != len(REQUESTS)+1
            or "PANIC" in log or not re.search(r"^login:", log, re.M)
            or log.count("[BOOT] protocol:") != 1):
        raise ValueError(f"{path}: wrong workload or failed boot")
    layers = int(header[1])
    # Firmware unload is attempted even when teardown fails. Require the
    # successful close of both channels and the RM client before the halt.
    body = plan(layers, True)[0]["q4"]
    expected = [
        "[NV-GSP] inference ready", "[TTFT] " + lines[0],
        f"[NV-GSP] inference completed={body} q4={body} fp32=0 q4k=0 q6k=0",
        *("[TTFT] " + s for s in lines[1:]), "[STORY] PASS",
        "[POWER] begin shutdown", "[POWER] all children reaped",
        "[POWER] synced; requesting shutdown attempt=1",
        *dispatch(layers, width, arena=arena),
        "[NV-GSP] native copy teardown verified", "[NV-GSP] RM cycle verified",
        "[NV-GSP] unload acknowledged", "[NV-GSP] shutdown complete, RISC-V halted CPUCTL=00000410",
        "[AEGIS] System halted.",
    ]
    observed = re.findall(r"(?:\[NV-GSP\] (?:live stop |programs |tiled |tmma |flash |attention |prefill |selection |"
                          r"decoder |inference |live drained |channel teardown |compute batches=|math drained |"
                          r"persistent firmware fault|native copy teardown |RM cycle |unload |shutdown )|"
                          r"\[POWER\] (?:begin |all |synced;)|\[TTFT\] |\[STORY\] |\[AEGIS\] System halted).*", log)
    if observed != expected:
        for got, want in zip(observed, expected):
            if got != want:
                raise ValueError(f"{path}: expected {want}, got {got}")
        raise ValueError(f"{path}: missing or extra driver records")
    samples = []
    for line, (name, n) in zip(lines[1:], REQUESTS):
        uploads = (310 if layers == 24 else 540) if name == "cold" else 0
        match = re.fullmatch(rf"{name} n={n} uploads={uploads} prefix_ns=(\d+) first_ns=(\d+) "
                             r"rest_ns=(\d+) ids=(\d+(?:,\d+)*)", line)
        if not match:
            raise ValueError(f"{path}: incorrect {name} request or upload count")
        prefix, first, rest = map(int, match.groups()[:3])
        ids = tuple(map(int, match[4].split(",")))
        if (not 0 < prefix < first < 2**64 or not 0 <= rest < 2**64
                or (rest == 0) != (n == 8192) or len(ids) != (1 if n == 8192 else 32)
                or max(ids) >= 151936):
            raise ValueError(f"{path}: invalid tokens or timing for {name}")
        samples.append((first, rest, ids))
    if samples[0][2] != samples[4][2] or len({s[2] for s in samples[1:4]}) != 1:
        raise ValueError(f"{path}: inconsistent repeated tokens")
    return layers, width, arena, samples


def capture(path):
    layers, width, _, samples = capture_driver(path)
    return layers, width, samples


def read(path, wide):
    layers, width, samples = capture(path)
    if (width > 8) != wide:
        raise ValueError(f"{path}: unexpected prefill width {width}")
    return layers, samples


# Native Fishbowl, GB205, llama.cpp a5377922, CUDA 13.1. One stream, GPU
# greedy selection, 512-row FlashAttention, FP16 KV, Qwen2.5 Instruct Q4_0.
# Warm median (ms, tokens/s), then SHA-256 of the 161 original LoricaOS
# predictions as little-endian uint32s. This is a timing reference, not
# a requirement to reproduce CUDA's different intermediate rounding.
FISHBOWL = {
    24: ([(3.084412, 866.876005), (44.772503, 791.384225), (188.294575, None)],
         "a728c4fbb8742fc87241c7242bd4dd4a299253a2a7c42a59c4dafad2b97c66cf"),
    28: ([(4.759436, 461.123620), (97.972343, 432.330796), (422.974028, None)],
         "fbd597876926b40ddb74f444cb21b18c56e14709672f0874d1baaf2c7d04f7f5"),
}


def warm_rates(runs):
    # Slot zero includes model upload on the guest. Never include it.
    for n, slots in ((36, (1, 2, 3)), (2247, (4,)), (8192, (5,))):
        samples = [run[i] for run in runs for i in slots]
        ms = median(s[0] / 1e6 for s in samples)
        tps = median(31e9 / s[1] for s in samples) if n != 8192 else None
        yield n, ms, tps


def fishbowl(paths):
    runs = {layers: [] for layers in FISHBOWL}
    seen = set()
    drivers = set()
    for path in paths:
        layers, width, arena, samples = capture_driver(path)
        ids = b"".join(t.to_bytes(4, "little") for _, _, tokens in samples for t in tokens)
        if sha256(ids).hexdigest() != FISHBOWL[layers][1]:
            raise ValueError(f"{path}: predictions differ from the LoricaOS reference")
        # A new filename or extra boot chatter does not make a repeat.
        timing = (layers, tuple((first, rest) for first, rest, _ in samples))
        if timing in seen:
            raise ValueError(f"{path}: duplicate boot")
        seen.add(timing)
        drivers.add((width, arena))
        runs[layers].append(samples)
    if len(drivers) != 1 or not runs[24] or len(runs[24]) != len(runs[28]):
        raise ValueError("supply equal numbers of boots for both sizes from one driver generation")

    print("Warm GPU speed relative to native Linux on Fishbowl, 512-row FlashAttention")
    print("Model      Input   Metric    LoricaOS      Linux   75% target    Speed")
    hits = 0
    for layers, boots in runs.items():
        model = "0.5B" if layers == 24 else "1.5B"
        for (n, ms, rate), (ref_ms, ref_rate) in zip(warm_rates(boots), FISHBOWL[layers][0]):
            for unit, actual, ref in (("ms", ms, ref_ms), ("tok/s", rate, ref_rate)):
                if ref is None:
                    continue
                speed = ref / actual if unit == "ms" else actual / ref
                target = ref / .75 if unit == "ms" else ref * .75
                hits += speed >= .75
                print(f"{model:6} {n:9} {unit:>8} {actual:11.3f} {ref:10.3f} {target:12.3f} {speed:8.2%}")
    print(f"{hits}/10 targets met across {len(seen)} boots")


def compare(before, after):
    layers, old_width, old = capture(before)
    shape, new_width, new = capture(after)
    if old_width > new_width:
        raise ValueError("Pass the smaller batch width first")
    if old_width == new_width and old == new:
        raise ValueError("Duplicate timing samples")
    if layers != shape or any(a[2] != b[2] for a,b in zip(old, new)):
        raise ValueError("Model or token predictions differ between boots")
    print(f"{MODELS[layers]} | 161 matching predictions | first piece from pretokenized input")
    print("Prompt            First token (ms)          Speedup   Remaining tokens/s")
    for name, group in (("2247 cold", slice(1)), ("36 warm median", slice(1,4)),
                        ("2247 warm", slice(4,5)), ("8192 warm", slice(5,6))):
        a, b = [median(s[0] for s in run[group]) for run in (old,new)]
        rates = [median(s[1] for s in run[group]) for run in (old,new)]
        rest = f"{31e9/rates[0]:7.2f} → {31e9/rates[1]:7.2f}" if rates[0] else "context full"
        print(f"{name:15} {a/1e6:9.2f} → {b/1e6:9.2f}     {a/b:5.2f}×   {rest}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fishbowl", action="store_true",
                        help="compare both model sizes to the native RTX 5070 reference")
    parser.add_argument("logs", type=Path, nargs="+")
    args = parser.parse_args()
    try:
        if args.fishbowl:
            fishbowl(args.logs)
        elif len(args.logs) == 2:
            compare(*args.logs)
        else:
            parser.error("expected BEFORE.serial AFTER.serial")
    except (OSError, ValueError) as err:
        parser.error(str(err))
