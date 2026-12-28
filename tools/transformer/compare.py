#!/usr/bin/env python3
"""Compare two GPU storytest boots. Use verify.py separately for the full model oracle."""
import argparse
from pathlib import Path
import re

from storylog import MODELS, calls, gpu_counters, plan, read_run


def compare(before, after, cpu_baseline=False, batched=False):
    layers, cpu, resident, old = read_run(before, gpu=not cpu_baseline)
    new_layers, new_cpu, _, new = read_run(after, resident=True, batched=batched)
    if (layers, cpu) != (new_layers, new_cpu):
        raise ValueError("model or CPU backend changed")
    for name in calls(layers):
        if old[name].text != new[name].text or old[name].ids != new[name].ids:
            raise ValueError(f"{name} generated text or verified token IDs changed")
    print(f"{MODELS[layers]} {cpu} | identical continuations and verified winners")
    if any(s.selected_ns for s in (*old.values(), *new.values())):
        print("Comparing full-score decodes. Use --selection with one log for the GPU replay.")
    if layers >= 24:
        print("Prompt   Rows   Batches   Prefill (ms)                  Through first token (ms)")
        for name, steps in calls(layers).items():
            a, b = old[name], new[name]
            first = (a.prefill_ns + a.first_ns) / 1e6
            new_first = (b.prefill_ns + b.first_ns) / 1e6
            print(f"{name:6}   {steps-32:2}    {a.batches} → {b.batches}     "
                  f"{a.prefill_ns/1e6:7.2f} → {b.prefill_ns/1e6:7.2f} ({a.prefill_ns/b.prefill_ns:.2f}×)    "
                  f"{first:7.2f} → {new_first:7.2f} ({first/new_first:.2f}×)")
    print("Decode timings exclude prefill.")
    print("Prompt   First step (ms)   Tokens/s, all 32         Tokens/s, last 31        Max abs logit error")
    for name in calls(layers):
        first, total, err = old[name][2:5]
        new_first, new_total, new_err = new[name][2:5]
        rest, new_rest = total - first, new_total - new_first
        print(f"{name:5} {first/1e6:7.2f} → {new_first/1e6:7.2f}   "
              f"{32e9/total:6.2f} → {32e9/new_total:6.2f} ({total/new_total:.2f}×)   "
              f"{31e9/rest:6.2f} → {31e9/new_rest:6.2f} ({rest/new_rest:.2f}×)   "
              f"{err:.9f} → {new_err:.9f}")
    if cpu_baseline:
        return
    if any(s.selected_ns for s in old.values()) != any(s.selected_ns for s in new.values()):
        print("Skipping traffic comparison because only one boot includes an extra selection pass.")
        return
    _, size, _ = plan(layers, resident)
    _, new_size, _ = plan(layers, True)
    steps = sum(calls(layers).values())
    # read_run already checked both drains against the model and prompt shapes.
    logs = [path.read_text(errors="replace") for path in (before, after)]
    old_grids, new_grids = (int(re.search(r"\[NV-GSP\] inference drained completed=(\d+)", log)[1])
                            for log in logs)
    print(f"Projection tiles {old_grids:,} → {new_grids:,} | "
          f"weight payload {size if resident else steps*size:,} → {new_size:,} bytes")
    old_copies, new_copies = (int(re.search(r"\[NV-GSP\] live drained bursts=0 issued=(\d+)", log)[1])
                              for log in logs)
    print(f"Copy submissions {old_copies:,} → {new_copies:,} ({(new_copies/old_copies-1):+.1%})")
    print("Projection tiles, weight bytes and copy submissions include both prompts and prefill.")
    if not resident:
        print("Baseline bytes are calculated from GGUF shapes.")


def selection(path):
    """Compare two readback paths with identical inputs on a single boot."""
    layers, _, _, samples = read_run(path, selection=True)
    print(f"{MODELS[layers]} | 32 identical predictions per prompt | tokens/s excluding prefill")
    print("Prompt   CPU selection   GPU selection   Speedup   GPU prefill (ms)   GPU first step (ms)")
    for name, s in samples.items():
        print(f"{name:<7} {32e9/s.total_ns:13.2f}   {32e9/s.selected_ns:13.2f}"
              f"   {s.total_ns/s.selected_ns:6.2f}×   {s.selected_prefill_ns/1e6:16.2f}"
              f"   {s.selected_first_ns/1e6:19.2f}")
    old = sum(s.total_ns for s in samples.values())
    new = sum(s.selected_ns for s in samples.values())
    print(f"Combined: {64e9/old:.2f} → {64e9/new:.2f} tokens/s ({(old/new-1):+.1%})")
    print("Guarded readback per step: 607,752 → 16 bytes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", type=Path, nargs="*", metavar="SERIAL")
    parser.add_argument("--plan", action="store_true", help="show expected resident GPU totals")
    parser.add_argument("--decoder", action="store_true", help="show whole-decoder counters with --plan")
    parser.add_argument("--batched", action="store_true",
                        help="require a batched Qwen GPU run for AFTER, or show its counters with --plan")
    parser.add_argument("--cpu", action="store_true", help="use a CPU baseline instead of a GPU baseline")
    parser.add_argument("--selection", action="store_true",
                        help="compare GPU and CPU greedy selection on the same GPU boot")
    args = parser.parse_args()
    if args.selection:
        if len(args.logs) != 1 or args.plan or args.cpu:
            parser.error("supply one selection benchmark log")
        try:
            selection(args.logs[0])
        except (OSError, ValueError) as exc:
            parser.error(str(exc))
    elif args.plan and not args.logs and not args.cpu:
        for layers, name in MODELS.items():
            if not args.batched or layers >= 24:
                print(name, gpu_counters(layers, True, decoder=args.decoder, batched=args.batched))
    elif not args.plan and not args.decoder and len(args.logs) == 2:
        try:
            compare(*args.logs, cpu_baseline=args.cpu, batched=args.batched)
        except (OSError, ValueError) as exc:
            parser.error(str(exc))
    else:
        parser.error("provide BEFORE.serial AFTER.serial or --plan")


if __name__ == "__main__":
    main()
