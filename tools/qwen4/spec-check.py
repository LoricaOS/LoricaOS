#!/usr/bin/env python3
"""Check and summarize runner MODEL suite captures. Compare identical builds for token parity."""
import argparse
from pathlib import Path
import re
from statistics import median

from verify_runner import IDS, LONG_IDS, PROMPT, LONG_PROMPT, SHUTDOWN

PROMPTS = {
    "capital": (6, PROMPT),
    "planets": (64, LONG_PROMPT),
    "weekdays": (64, "34072,11,7348,11,7670,11,7548,11,6394,11,7483,11,7043,13,6796,11,"
                     "7348,11,7670,11,7548,11,6394,11,7483,11,7043,13,6796,11"),
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def summary(block, window, steps, rounds, seen):
    runs = re.findall(r"\[Q4\] run=(\d+) first_ns=(\d+) rest_ns=(\d+) ids=([\d,]+)$", block, re.M)
    text = re.findall(r"\[Q4\] text=(.+)$", block, re.M)
    calls = re.findall(r"\[STEP\] run=(\d+) calls=(\d+) min_ns=(\d+) median_ns=(\d+) max_ns=(\d+)$", block, re.M)
    spec = re.findall(r"\[SPEC\] run=(\d+) window=(\d+) calls=(\d+) proposed=(\d+) accepted=(\d+) rollbacks=(\d+)$",
                      block, re.M)
    require(len(runs) == len(text) == len(calls) == rounds and len(spec) == (rounds if window else 0),
            "missing or duplicate rows")
    profile = re.findall(r"^\[Q4-TIME\] run=(\d+) lookup=(\d+) inject=(\d+) draft=(\d+) "
                         r"handoff=(\d+) target=(\d+) sync=(\d+) select=(\d+) rollback=(\d+) other=(\d+)$",
                         block, re.M)
    require(len(profile) == block.count("[Q4-TIME]") and len(profile) in (0, rounds),
            "incomplete stage profile")
    samples = []
    proposed = accepted = rollbacks = 0
    for i, (r, first, rest, ids) in enumerate(runs):
        first, rest = int(first), int(rest)
        j, count, lo, mid, hi = map(int, calls[i])
        require(i == int(r) == j and ids == runs[0][3] and text[i] == text[0], "repeat changed")
        require(len(ids.split(",")) == steps and all(0 <= int(t) < 248320 for t in ids.split(",")),
                "incorrect output tokens")
        require(0 < first and 0 < lo <= mid <= hi and lo * count <= rest <= hi * count and
                first + rest < 2**64 and (first, rest) not in seen, "invalid or duplicate timing")
        seen.add((first, rest))
        if window:
            j, w, c, proposed, accepted, rollbacks = map(int, spec[i])
            require((j, w, c) == (i, window, count) and spec[i][2:] == spec[0][2:] and
                    proposed <= count * window and rollbacks <= proposed - accepted <= rollbacks * window and
                    rollbacks <= count, "inconsistent speculation counters")
        require(count + accepted == steps - 1, "incorrect target call count")
        if profile:
            run, *parts = map(int, profile[i])
            require(i == run and sum(parts) == rest and parts[4] > 0 and
                    (window or not (parts[1] or parts[2] or parts[7])),
                    "incorrect decode profile")
        samples.append((first, rest))
    warm = samples[1:] or samples
    ttft = median(first / 1e6 for first, _ in warm)
    speed = median((steps - 1) * 1e9 / rest for _, rest in warm)
    return (runs[0][3], text[0]), ttft, speed, accepted, proposed, rollbacks


def counters(log, marker):
    require(log.count(marker) == 1, f"missing or duplicate counters for {marker}")
    line = log[log.index(marker):].splitlines()[0]
    print(line)
    return {key: int(val) for key, val in re.findall(r"(\w+)=(-?\d+)", line)}


def kernel_counts(log, label, expected):
    actual = re.findall(r"\[NV-GSP\] Qwen4 " + label, log)
    require(len(actual) == 1 and tuple(map(int, actual[0])) == expected,
            f"kernel counts differ for {label.split('=')[0]}")


def batch_size(calls, total, maximum, limit):
    # At least one call must have reached the reported maximum.
    require(calls > 0 and 1 <= maximum <= limit and calls + maximum - 1 <= total <= calls * maximum,
            "invalid batch count")


def projections(log, guest, draft_width=8):
    c = counters(log, "[GPU] routes=")
    hits, dense = c["expert_hits"], c["dense_hits"]
    multi = "[GPU-MULTI]" in log or "Qwen4 verification " in log
    grouped = multi or any(tag in log for tag in ("[GPU-CHAIN]", "Qwen4 chains ", "Qwen4 launches ", "expert_tiles="))
    batched = grouped or "[GPU-BATCH]" in log or "Qwen4 batches expert=" in log
    wide = "[Q8-PROJ]" in log
    extended = "[Q8-EXT]" in log
    dense_mib = 2560 if extended else 1536 if wide else 1024
    bf_tiles = bf_uploads = bf_calls = 0
    if "[BF16]" in log or "Qwen4 BF16 " in log:
        bf = counters(log, "[BF16] calls=")
        bf_tiles, bf_uploads, bf_calls = bf["tiles"], bf["uploads"], bf["calls"]
        require(extended and 0 < bf_uploads <= 82*4 and bf_uploads % 4 == 0 and
                0 < 4*bf_calls <= bf_tiles <= 4*bf_calls*(draft_width+1) and bf_tiles % 4 == 0,
                "invalid BF16 projection counts")
        if guest:
            kernel_counts(log, r"BF16 calls=(\d+) tiles=(\d+)", (bf_calls, bf_tiles))
        if "[GPU-CHECK]" in log:
            checks = re.findall(r"^\[BF16-CHECK\] tiles=(\d+) max_abs=(\S+)$", log, re.M)
            require(len(checks) == 1 and int(checks[0][0]) == bf_tiles and float(checks[0][1]) == 0,
                    "missing or divergent BF16 comparison")
    elif "[BF16-CHECK]" in log:
        raise ValueError("unexpected BF16 comparison")
    dense_total = dense + bf_tiles
    prompt_width = 0
    if "[GPU-PREFILL]" in log:
        p = counters(log, "[GPU-PREFILL] calls=")
        prompt_width = p["max_tokens"]
        require(extended and multi and 2 <= prompt_width <= 7 and
                0 < p["calls"] <= p["routes"] <= 8*p["tokens"] and
                2*(p["calls"]-1)+prompt_width <= p["tokens"] <= p["calls"]*prompt_width,
                "invalid prefill expert counts")
    max_width = max(prompt_width, draft_width+1)
    extra_hits = extra_uploads = 0
    short_hits = short_uploads = 0
    if "[Q8-SHORT]" in log:
        s = counters(log, "[Q8-SHORT] hits=")
        short_hits, short_uploads = s["hits"], s["uploads"]
        require(extended and 0 < short_hits < dense and 0 < short_uploads <= 320,
                "invalid compact projection counts")
    if extended:
        extra = counters(log, "[Q8-EXT] hits=")
        extra_hits, extra_uploads = extra["hits"], extra["uploads"]
        require(wide and short_hits < extra_hits < dense and 0 < extra_uploads-short_uploads <= 200,
                "invalid extended projection counts")
    draft_hits = draft_uploads = 0
    if "[Q8-DRAFT]" in log:
        draft = counters(log, "[Q8-DRAFT] hits=")
        draft_hits, draft_uploads = draft["hits"], draft["uploads"]
        require(wide and draft_width and 0 <= draft_uploads <= (160 if extended else 70) and
                0 <= draft_hits < dense and min(draft["heads"], draft["layers"]) >= 0 and
                0 < draft["heads"] + draft["layers"] == draft_hits + draft_uploads,
                "invalid draft projection counts")
    if wide:
        q8 = counters(log, "[Q8-PROJ] hits=")
        # The extended table also fits blk.1.ple_key, eight 960-row tiles.
        require(grouped and 0 < q8["uploads"] - extra_uploads <= (448 if extended else 440) and
                extra_hits < q8["hits"] < dense-draft_hits and
                0 < c["dense_uploads"] - q8["uploads"] - draft_uploads <= 258,
                "invalid wide projection counts")
    packed = hits
    routes = 0
    if grouped:
        chain = counters(log, "[GPU-CHAIN] calls=")
        calls, routes = chain["calls"], chain["routes"]
        if multi and not draft_width and not prompt_width:
            # The runner always prints this row. The kernel only emits
            # its counterpart when a multi-token submission completed.
            m = counters(log, "[GPU-MULTI] calls=")
            require(m == dict(calls=0, routes=0, tokens=0, max_tokens=0, max_routes=0)
                    and "Qwen4 verification " not in log, "unexpected multi-token work in greedy decoding")
        elif multi:
            m = counters(log, "[GPU-MULTI] calls=")
            windows, hot, tokens = m["calls"], m["routes"], m["tokens"]
            peak, width = m["max_routes"], m["max_tokens"]
            # A token can have zero resident routes. A submitted window
            # always has at least one route and spans two to nine tokens.
            batch_size(windows, hot, peak, 8*width)
            require(2 <= width <= max_width and 2*(windows-1)+width <= tokens <= windows*width
                    and hot <= 8*tokens and peak <= chain["max"]
                    and chain["max"] <= max(peak, 8), "invalid multi-token counts")
            if prompt_width:
                require(prompt_width <= width and p["calls"] <= windows and p["tokens"] <= tokens and
                        p["routes"] <= hot and (draft_width or
                        (p["calls"], p["tokens"], p["routes"]) == (windows, tokens, hot)),
                        "prefill counts differ from multi-token work")
            single = calls - windows
            require(0 <= single <= routes-hot <= single*8 and
                    (chain["max"] == peak or routes-hot >= single-1+chain["max"]),
                    "incorrect single-token remainder")
            if guest:
                kernel_counts(log, r"verification calls=(\d+) experts=(\d+) tokens=(\d+) max=(\d+)",
                              (windows, hot, tokens, peak))
        if calls:
            batch_size(calls, routes, chain["max"], 8*max_width if multi else 8)
        else:
            require(routes == chain["max"] == 0, "unexpected fused routes")
        # A chain executes gate, up and down projections plus activation.
        packed += 3 * routes
        if guest and (calls or "Qwen4 chains " in log):
            # New dispatch covers every selected route in each of three grids.
            # Keep legacy 4-grids-per-expert recordings verifiable too.
            grids = re.findall(r"\[NV-GSP\] Qwen4 chains calls=\d+ experts=\d+ grids=(\d+)", log)
            expected = 3 * calls if wide or grids == [str(3 * calls)] else 4 * routes
            kernel_counts(log, r"chains calls=(\d+) experts=(\d+) grids=(\d+)", (calls, routes, expected))
    require(c["error"] == 0 and hits >= 0 and packed > 0 and dense > 0, "missing or failed projections")
    limit = ((4608 + dense_mib) << 20) if batched else 2**30
    require(0 < c["resident_bytes"] <= limit, "invalid GPU residency")
    if guest:
        # Batched expert promotion stores a tile without computing a dot
        # product. Legacy expert and current dense uploads also compute.
        kernel_counts(log, r"packed expert=(\d+) output=(\d+)",
                      (packed if batched else hits + c["expert_uploads"], dense + c["dense_uploads"]))
    if "[GPU-CHECK]" in log:
        # A fused route verifies the final down result once. Unfused
        # projections verify each individual matrix and vocabulary tile.
        checks = re.findall(r"^\[GPU-CHECK\] Q4_K_2048=(\d+) max_abs=(\S+) "
                            r"Q4_K_512=(\d+) max_abs=(\S+) Q8_0=(\d+) max_abs=(\S+)$", log, re.M)
        require(len(checks) == 1, "missing or duplicate numerical summary")
        gate, x, down, y, vocab, z = checks[0]
        require(all(float(v) == 0 for v in (x, y, z)), "GPU and CPU projection values differ")
        require(int(down) >= routes and int(gate) + int(down) == hits + routes and
                int(vocab) == dense + c["dense_uploads"], "incomplete GPU comparison")
        if extended:
            print(f"{int(gate)+int(down)+int(vocab)+bf_tiles:,} checked projection tiles")
        else:
            print(f"{int(gate)*512 + int(down)*2048 + int(vocab)*960:,} checked projection outputs")
    prefill_tiles = 0
    if "[Q8-PREFILL]" in log:
        f = counters(log, "[Q8-PREFILL] windows=")
        prefill_tiles = f["tiles"]
        require(extended and 0 < 2*f["windows"] <= f["columns"] <= 64*f["windows"] and
                f["columns"] <= prefill_tiles <= min(q8["hits"], 12*f["columns"]),
                "invalid wide prefill counts")
    if "[Q8-WIDE]" in log:
        w = counters(log, "[Q8-WIDE] windows=")
        require(wide and 0 <= 2*w["windows"] <= w["columns"] <= (draft_width+1)*w["windows"]
                and w["columns"] <= w["tiles"] <= min(q8["hits"]-prefill_tiles, w["columns"]*12),
                "invalid wide verification counts")
    if "[Q8-VERIFY]" in log:
        v = counters(log, "[Q8-VERIFY] windows=")
        windows, columns, tiles = v["windows"], v["columns"], v["tiles"]
        require(wide and 0 <= 2*windows <= columns <= (draft_width+1)*windows and
                columns <= tiles <= min(dense-q8["hits"]-draft_hits, columns*258), "invalid verification head counts")
    if batched:
        slots = c["expert_uploads"] - c["replacements"]
        dense_tiles = c["dense_uploads"]
        dense_bytes = ((dense_tiles-short_uploads)*960*64 + short_uploads*960*8)*34 + (bf_uploads << 20)
        require(packed <= c["routes"] and 0 <= c["replacements"] and 0 < slots <= 8192 and
                0 < dense_bytes <= (dense_mib << 20) and
                c["resident_bytes"] == slots * 576 * 1024 + dense_bytes,
                "resident tile accounting differs")
        if "[Q4-EXPERT]" in log:
            expert = counters(log, "[Q4-EXPERT]")
            # Only fused misses are counted. Each executes all three projections on
            # the CPU. Spare promotions can fill unused slots but never evict.
            require(set(expert) == {"cold", "vnni", "spare_uploads"} and
                    expert["vnni"] in (0, 1) and 0 <= expert["spare_uploads"] <= slots and
                    0 <= 3 * expert["cold"] <= c["routes"] - packed,
                    "invalid cold expert counters")
        b = counters(log, "[GPU-BATCH] expert_calls=")
        if hits:
            batch_size(b["expert_calls"], hits, b["expert_max"], 16 if grouped else 8)
        else:
            require(b["expert_calls"] == b["expert_max"] == 0, "unexpected expert batches")
        batch_size(b["dense_calls"], dense_total, b["dense_max"], 64 if grouped else 8)
        require(bf_calls < b["dense_calls"], "missing Q8 dense calls")
        if "[Q8-WINDOW]" in log or "Qwen4 Q8 windows " in log:
            window = counters(log, "[Q8-WINDOW] calls=")
            calls, cols, tiles, peak = (window[key] for key in ("calls", "columns", "tiles", "max_columns"))
            if draft_width or (prefill_tiles and calls):
                require(wide and 0 < calls <= b["dense_calls"]-bf_calls and 2 <= peak <= 9 and
                        2*(calls-1)+peak <= cols <= calls*peak and
                        cols <= tiles <= min(dense, calls*b["dense_max"]), "invalid Q8 window counts")
                if guest:
                    kernel_counts(log, r"Q8 windows calls=(\d+) columns=(\d+) tiles=(\d+) max=(\d+)",
                                  (calls, cols, tiles, peak))
            else:
                require(calls == cols == tiles == peak == 0 and "Qwen4 Q8 windows " not in log,
                        "unexpected Q8 window work")
        if grouped:
            require(0 <= chain["pairs"] <= b["expert_calls"], "invalid paired batch count")
        if guest:
            unit = "tiles" if grouped else "grids"
            kernel_counts(log, rf"batches expert=(\d+) dense=(\d+) expert_{unit}=(\d+) dense_{unit}=(\d+)",
                          (b["expert_calls"], b["dense_calls"], hits, dense_total))
            if grouped:
                launches = counters(log, "[NV-GSP] Qwen4 launches expert=")
                require(b["expert_calls"] <= launches["expert"] <= hits and
                        b["dense_calls"] <= launches["dense"] <= dense_total, "invalid grouped GPU launches")


def attention(log, guest, draft_width=8):
    c = counters(log, "[ATTN] gdn=")
    gdn = c["gdn"]
    if "[STATE] seeds=" in log or "Qwen4 state seeds=" in log:
        s = counters(log, "[STATE] seeds=")
        state = s["seeds"], s["advances"], s["downloads"]
        require(0 <= s["downloads"] <= s["seeds"] and s["advances"] >= 0 and
                (not s["advances"] or s["seeds"] > 0), "invalid recurrent counts")
        gdn += s["seeds"] + s["advances"]
        if guest:
            kernel_counts(log, r"state seeds=(\d+) advances=(\d+) downloads=(\d+)", state)
    require(c["failed_gdn"] == c["failed_attn"] == 0 and gdn > 0 and c["attn"] > 0,
            "missing or failed attention work")
    if "[ATTN-WINDOW]" in log:
        w = counters(log, "[ATTN-WINDOW] gdn=")
        steps, tokens, replay, attn, queries = (w[key] for key in ("gdn", "tokens", "replay", "attn", "queries"))
        if draft_width:
            limit = draft_width + 1
            require(0 < steps <= gdn-c["gdn"] and steps <= tokens <= limit*steps and
                    0 <= replay <= limit*steps and 0 < attn <= c["attn"] and
                    2*attn <= queries <= limit*attn, "invalid attention windows")
        else:
            require(steps == tokens == replay == attn == queries == 0, "unexpected attention windows")
    if guest:
        # Init tests each operation once before resetting user counters.
        kernel_counts(log, r"gated_delta=(\d+) attention=(\d+)", (gdn + 1, c["attn"] + 1))


def report(path, seen, guest=False):
    """Return the records, workload profile and verdict used by parity checks."""
    return _report(path, seen, guest)[:3]


def check_windows(log):
    # Existing captures can predate any one feature. A combined hardware
    # test must require evidence of all of them, including accepted replay.
    for name, fields in (("Q8-DRAFT", ("heads", "layers")), ("Q8-WIDE", ("windows",)),
                         ("Q8-WINDOW", ("calls",)), ("Q8-VERIFY", ("windows",)),
                         ("ATTN-WINDOW", ("gdn", "attn", "replay"))):
        lines = re.findall(rf"^\[{name}\] (.*)$", log, re.M)
        require(len(lines) == 1, f"missing or duplicate {name} counters")
        for key in fields:
            values = re.findall(rf"(?:^| ){key}=(\d+)(?= |$)", lines[0])
            require(len(values) == 1 and int(values[0]) > 0, f"no {name} {key} work")


def _report(path, seen, guest, require_windows=False):
    log = path.read_text(errors="replace").replace("\r", "")
    replay = "[GPU-CHECK]" in log
    require("PANIC" not in log and log.count("[Q4] start") == 1 and
            log.count("[Q4] model=qwen4exp layers=40 vocab=248320 bytes=32880804352 load_ns=") == 1,
            "wrong model or failed startup")
    records = {}
    valid = log.count("[Q4] PASS") == 1 and "[Q4] FAIL" not in log
    if guest:
        shutdown = re.findall(r"(?:\[POWER\] (?:begin |all |synced;)|\[AEGIS\] System halted).*", log)
        valid &= shutdown == SHUTDOWN and log.find("[Q4] PASS") < log.find(SHUTDOWN[0])
    blocks = re.split(r"\[SUITE\] case=(\w+) window=([0-8]) gpu=([0-3])\n", log)[1:]
    require(len(blocks) in (12, 24), "expected three prompts, with optional draft comparisons")
    width = int(blocks[5]) if len(blocks) == 24 else 0
    expected = [(case, w) for case in PROMPTS for w in ([0, width] if width else [0])]
    require(len(expected) * 4 == len(blocks), "invalid draft width")
    config = None
    print(path)
    neural = "[NEURAL]" in log
    dflash = "[DFLASH]" in log
    require(sum((neural, dflash, "[LEARN]" in log)) <= 1, "mixed draft models")
    tag = "DFLASH" if dflash else "NEURAL" if neural else "LEARN"
    learned = f"[{tag}]" in log
    learned_hits = 0
    model = []
    pointer = "[POINTER]" in log
    if pointer:
        fit = counters(log, "[POINTER] examples=")
        require(neural and 0 < fit["positive"] < fit["examples"] <= 1024 and
                fit["hidden"] == 16 and fit["span"] == 4, "invalid pointer model")
        model.append(("POINTER", fit["examples"], fit["positive"]))
    if dflash:
        params = counters(log, "[DFLASH] block=")
        require(width and params.get("block") == 8 and params.get("top_k") == 16 and
                params.get("layers") == 5 and params.get("mask") == 248077 and
                params.get("load_ns", 0) > 0, "incorrect DFlash2 companion")
        model.append((tag, params["block"], params["top_k"], params["layers"], params["mask"]))
    elif learned:
        fit = counters(log, f"[{tag}] fit_tokens=")
        require(width and 0 < fit["rows"] <= fit["fit_tokens"] and fit["fit_ns"] > 0, "invalid learned fit")
        if neural:
            require(fit["hidden"] == 24 and fit["epochs"] == 20, "invalid neural training")
        model.append((tag, fit["fit_tokens"], fit["rows"]))
    for i, key in enumerate(expected):
        name, w, gpu, block = blocks[i * 4:i * 4 + 4]
        w = int(w)
        require(key == (name, w), "unexpected prompt order or draft width")
        steps, prompt = PROMPTS[name]
        require(f"[Q4] prompt n={len(prompt.split(','))} ids={prompt}\n" in block, "wrong prompt")
        profile = re.search(rf"\[Q4\] cpu threads=(\d+) context=512 batch=64 steps={steps} rounds=(\d+)\n", block)
        require(profile, "missing profile")
        threads, rounds = map(int, profile.groups())
        if config is None:
            config = threads, rounds, gpu
            if replay:
                print(f"{threads} threads, GPU mask {gpu}, diagnostic only (CPU replay of GPU results)")
            else:
                sample = ("one initial round" if rounds == 1 else "one warm round" if rounds == 2
                          else f"median of {rounds - 1} warm rounds")
                print(f"{threads} threads, GPU mask {gpu}, {sample}")
            columns = "" if replay else "    TTFT ms      tok/s     gain"
            print(f"case       draft{columns}   accepted   rollbacks   tokens")
        require(config == (threads, rounds, gpu) and 1 <= threads <= 64 and 1 <= rounds <= 100,
                "inconsistent profile")
        output, first, speed, accepted, proposed, rollbacks = summary(block, w, steps, rounds, seen)
        records[key] = output, speed
        ref, base = records[name, 0]
        same = output == ref
        if w:
            valid &= same and block.count(f"[SUITE] case={name} matched={steps}/{steps}") == 1
            if name == "weekdays":
                valid &= accepted > 0
        times = "" if replay else f" {first:10.2f} {speed:10.2f} {speed/base:7.2f}x"
        print(f"{name:10s} {w:5d}{times} "
              f"{accepted:5d}/{proposed:<4d} {rollbacks:10d}   {'same' if same else 'DIFFER'}")
        rows = re.findall(rf"\[{tag}\] run=(\d+) proposed=(\d+) accepted=(\d+) rollbacks=(\d+)$", block, re.M)
        require(len(rows) == (rounds if learned and w else 0), "missing or duplicate learned counters")
        for r, row in enumerate(rows):
            run, p, a, rb = map(int, row)
            require(run == r and row[1:] == rows[0][1:] and a <= accepted and p <= proposed and
                    rb <= p - a <= rb * w and
                    rollbacks - rb <= proposed - p - (accepted - a) <= (rollbacks - rb) * w and
                    rb <= rollbacks, "inconsistent learned counters")
        if rows:
            print(f"  {tag.lower()} only   {a}/{p} accepted, {rb} rollbacks")
            learned_hits += a
            model.append((proposed, accepted, rollbacks, p, a, rb))
        if pointer:
            copies = re.findall(r"\[POINTER\] run=(\d+) proposed=(\d+) accepted=(\d+) rollbacks=(\d+)$",
                                block, re.M)
            require(len(copies) == len(rows), "missing or duplicate pointer counters")
            for r, row in enumerate(copies):
                run, cp, ca, cr = map(int, row)
                require(run == r and row[1:] == copies[0][1:] and ca <= a and cp <= p and
                        cr <= rb and cr <= cp-ca <= cr*min(4, w) and
                        rb-cr <= (p-cp)-(a-ca) <= (rb-cr)*w, "invalid pointer accounting")
            if copies:
                print(f"  pointer subset {ca}/{cp} accepted, {cr} rollbacks")
                model.append((cp, ca, cr))
    if "[Q4-TIME]" in log:
        require(log.count("[Q4-TIME]") == rounds*len(expected), "missing profile blocks")
    if learned:
        require(learned_hits > 0, "zero accepted learned proposals")
    if "[Q8-CPU]" in log:
        # Old captures predate this counter. With the pinned Q4 model a
        # draft suite always verifies multiple columns on the weekdays case.
        columns = counters(log, "[Q8-CPU]")
        vnni, groups = columns.get("vnni"), columns.get("groups", -1)
        require(vnni in (0, 1) and groups >= 0 and
                (groups > 0) == bool(vnni and width), "invalid Q8 verification dispatch")
    if require_windows:
        require(guest and int(gpu) == 3 and width and dflash, "expected a GPU DFlash2 verification suite")
        check_windows(log)
    if int(gpu) & 1:
        projections(log, guest, width)
    if int(gpu) & 2:
        attention(log, guest, width)
    if guest and int(gpu):
        valid &= ("inference drained completed=" in log and "RISC-V halted" in log and
                  "inference incomplete" not in log)
    # Trial counts and CPU replay affect timing comparability, not token parity.
    return records, (config[0], model), valid, config[1], replay


def check_pinned(records):
    # Compare with the independent reference as well as paired runs. A
    # common rounding change can make both executables agree on wrong IDs.
    week = PROMPTS["weekdays"][1].split(",")[2:16]
    expected = {"capital": IDS, "planets": LONG_IDS, "weekdays": ",".join((week*5)[:64])}
    for (name, window), ((ids, _), _) in records.items():
        require(ids == expected[name], f"{name} draft={window} differs from pinned token IDs")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pinned", action="store_true",
                        help="also compare to the known Q4_K_M outputs, even if host and guest agree")
    parser.add_argument("--require-windows", action="store_true",
                        help="require batched Q8, DFlash2, attention and recurrent replay on the guest")
    parser.add_argument("host", type=Path)
    parser.add_argument("guest", type=Path, nargs="?")
    args = parser.parse_args()
    if args.require_windows and not args.guest:
        parser.error("--require-windows needs both host and guest logs")
    try:
        seen = set()
        host, workload, valid, host_rounds, host_replay = _report(args.host, seen, False)
        if args.pinned:
            check_pinned(host)
        if args.guest:
            guest, profile, ok, guest_rounds, guest_replay = _report(args.guest, seen, True, args.require_windows)
            if args.pinned:
                check_pinned(guest)
            require(host.keys() == guest.keys() and workload == profile, "mismatched workloads")
            valid &= ok
            valid &= all(guest[key][0] == host[key][0] for key in host)
            comparable = valid and not (host_replay or guest_replay) and host_rounds == guest_rounds
            if host_replay or guest_replay:
                print("Skipping speed comparison because CPU replay is diagnostic only.")
            if host_rounds != guest_rounds:
                print(f"Skipping speed comparison because round counts differ "
                      f"(host {host_rounds}, guest {guest_rounds}).")
            for key, (output, speed) in host.items():
                actual, rate = guest[key]
                ratio = f"guest / host {rate/speed:7.2%}  " if comparable else ""
                print(f"{key[0]:10s} draft={key[1]}  {ratio}"
                      f"{'same tokens' if actual == output else 'DIFFERENT TOKENS'}")
        require(valid, "token divergence, missing speculation or GPU work, failed teardown or incomplete shutdown")
    except (OSError, ValueError, KeyError) as e:
        parser.error(str(e))
    print("PASS suite")


if __name__ == "__main__":
    main()
