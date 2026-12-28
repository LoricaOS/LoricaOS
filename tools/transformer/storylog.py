"""Read storytest serial records and independently calculate GPU traffic."""
import re
from typing import NamedTuple


# Projected tensors in the pinned GGUFs, excluding embeddings and norm vectors.
# Each tuple gives the type, input width, output rows and number of matrices.
MODELS = {6: "Stories15M", 8: "Stories42M", 12: "Stories110M", 24: "Qwen2.5-0.5B-Instruct",
          28: "Qwen2.5-1.5B-Instruct"}
SHAPES = {
    6: [("q4", 288, 288, 24), ("q4", 288, 768, 12), ("q4", 768, 288, 6),
        ("q8", 288, 32000, 1)],
    8: [("q4k", 512, 512, 28), ("q4k", 512, 1376, 16), ("q6k", 512, 512, 4),
        ("q8", 1376, 512, 4), ("q5", 1376, 512, 4), ("q6k", 512, 32000, 1)],
    12: [("q4k", 768, 768, 42), ("q4k", 768, 2048, 24), ("q6k", 768, 768, 6),
         ("q6k", 2048, 768, 6), ("q4k", 2048, 768, 6), ("q6k", 768, 32000, 1)],
    28: [("q4", 1536, 1536, 56), ("q4", 1536, 256, 56), ("q4", 1536, 8960, 56),
         ("q4", 8960, 1536, 28), ("q6k", 1536, 151936, 1)],
    24: [("q4", 896, 896, 48), ("q4", 896, 128, 48), ("q4", 896, 4864, 48),
         ("q4", 4864, 896, 24), ("q8", 896, 151936, 1)],
}
BLOCKS = {"q8": (32, 34), "q4": (32, 18), "q4k": (256, 144), "q6k": (256, 210), "fp32": (1, 4)}
# Three untimed prefill calls before the second prompt's 32 generated tokens.
CALLS = {"bos": 32, "girl": 35}
# All packed layouts issue one preprocessing grid per Q4_0 weight tile.
# The dual layout writes both compact blocks and FP16 panels in that grid.
TILED_VIDEO = 2592 << 20
EXPANDED_VIDEO = 8864 << 20
DUAL_VIDEO = 6240 << 20
PACKED_ARENAS = (TILED_VIDEO, EXPANDED_VIDEO, DUAL_VIDEO)


def program_copies(arena):
    return 5 if arena == DUAL_VIDEO else 4


def program_records(layers, counts, arena):
    tiled = arena in PACKED_ARENAS
    programs = 25 if arena == DUAL_VIDEO else 22 if tiled else 21
    records = [f"[NV-GSP] programs count={programs} transfers={program_copies(arena)}"]
    if tiled and layers >= 24:
        records.append(f"[NV-GSP] tiled weights={counts['q4']}")
    return records


def decode_aux(layers, tiled):
    # For Qwen the tiled driver also fuses the two residual adds into
    # the next RMS normalization. The prefix retains its original grids.
    per_layer = (5 if tiled else 7) if layers >= 24 else 6
    return layers * per_layer + 1


def math_record(grids, packed=0):
    # The three startup checks and one standalone transpose per Q4
    # upload use the same ring, outside the chained compute submissions.
    wraps = (3 + packed + grids) // 512
    return f"[NV-GSP] math drained issued=0 retired=0 wraps={wraps} fadd=00000000 matmul=00000000"


def video_bytes(log):
    tables = re.findall(r"native tables ready host=\d+ video=(\d+) directory=\d+ instance=(\d+)", log)
    if len(tables) > 1:
        raise ValueError("duplicate native table records")
    return int(tables[0][1]) - int(tables[0][0]) if tables else 0


def prompt_width(log, wide):
    """The 512-row driver reserves a larger video arena even for short prompts."""
    if video_bytes(log) in (1568 << 20, *PACKED_ARENAS):
        if not wide:
            raise ValueError("expected flash prefill with the 512-row arena")
        return 512
    return 64 if wide else 8


def projection_grids(layers, counts, width):
    """Physical body and full-step grids. Uploads and hits still count GGUF tiles."""
    if width == 512 and layers in (24, 28):
        # One QKV, attention output, gate, up and down per layer, and
        # a single vocabulary projection on each scored step.
        body = 5 * layers
        return body, body + 1
    return counts["q4"], sum(counts.values())


def calls(layers):
    return {"primes": 67, "ice": 71} if layers >= 24 else CALLS


def prefill(prompt=None, wide=False):
    """Count Qwen batches and actual rows, starting each prompt separately."""
    lengths = [n - 32 for name, n in calls(24).items() if prompt is None or name == prompt]
    width = 64 if wide else 8
    return sum((n + width - 1) // width for n in lengths), sum(lengths)


class PromptWork(NamedTuple):
    batches: int
    auxiliary: int
    copies: int
    fences: int
    dispatch: list


def prompt_work(layers, lengths, body, *, width, tensor):
    """Predict Qwen prefix work separately for each call to lt_prefill."""
    wide = width > 8
    dim, head = (896, 64) if layers == 24 else (1536, 128)
    sizes = [min(n - i, width) for n in lengths for i in range(0, n, width)]
    batches, rows = len(sizes), sum(sizes)
    # When all rotations fit in staging, they share the final submission
    # with the embedding tail. Longer rotation arrays are sent separately.
    capacity = 48 * 1024
    copies = fences = 0
    for n in sizes:
        inputs, phases = 4*n*dim, 4*n*head
        parts = (inputs+capacity-1)//capacity + (phases+capacity-1)//capacity
        fences += parts
        copies += parts if phases > capacity else (inputs+phases+capacity-1)//capacity
    dispatch = []
    if tensor or wide:
        # A partial final group of eight is masked when the batch has at
        # least one complete group. Smaller batches use FP32 projections.
        eligible = [n for n in sizes if n >= 8]
        if eligible:
            dispatch.append(f"[NV-GSP] tmma batches={len(eligible)} rows={sum(eligible)} "
                            f"grids={body*len(eligible)}")
    if wide:
        dispatch.append(f"[NV-GSP] flash batches={batches} rows={rows} grids={3*layers*batches}")
    auxiliary = layers * (8*batches if wide else 6*batches + rows)
    return PromptWork(batches, auxiliary, copies, fences, dispatch)


class ComputeWork(NamedTuple):
    kicks: int
    grids: int

    @property
    def record(self):
        return (f"[NV-GSP] compute batches={self.kicks} grids={self.grids} "
                f"waits={self.grids-self.kicks}")


def compute_work(layers, counts, width, batches, steps, selected, *, tiled=False, split_scores=0, split_picks=0):
    """A kick holds at most 14 grids and cannot span separate syscalls."""
    body, full = projection_grids(layers, counts, width)
    step = full + decode_aux(layers, tiled)
    work = ((batches, body + 8*layers), (steps-selected-split_scores, step),
            (selected-split_picks, step+2), (split_scores, step+layers), (split_picks, step+layers+2))
    return ComputeWork(sum(n*((g+13)//14) for n, g in work), sum(n*g for n, g in work))


def plan(layers, resident, *, aligned_q8=False):
    """Return per-step tile counts, one weight payload and its 48 KiB transfers."""
    counts = dict(q4=0, fp32=0)
    if resident:
        counts.update(q4k=0, q6k=0)
    if layers >= 24:
        counts["q8"] = 0
    size = transfers = 0
    for kind, width, rows, copies in SHAPES[layers]:
        fmt = kind if kind in counts else "fp32"
        values, stride = BLOCKS[fmt]
        row = width // values * stride
        # Align the 952-byte rows of the Q8 vocabulary to the 256-byte
        # resident tile boundary. The 2176-row tile still needs 43 copies.
        quantum = 32 if aligned_q8 and fmt == "q8" else 16
        tile = min(4096, (2 << 20) // row) // quantum * quantum
        counts[fmt] += copies * ((rows + tile - 1) // tile)
        size += copies * rows * row
        for start in range(0, rows, tile):
            payload = min(rows - start, tile) * row
            transfers += copies * ((payload + 49151) // 49152)
    return counts, size, transfers


def gpu_counters(layers, resident, prompt=None, decoder=False, batched=False, selection=False, wide=False):
    counts, size, _ = plan(layers, resident)
    steps = calls(layers)[prompt] if prompt else sum(calls(layers).values())
    tiles = sum(counts.values())
    if batched:
        if layers < 24 or not resident:
            raise ValueError("batched prefill requires resident Qwen weights")
        batches, rows = prefill(prompt, wide)
        steps -= rows
    launches = {kind: n * steps for kind, n in counts.items()}
    # The guest reports scored steps and prefill separately. The driver
    # counts each batch's body grids too, but skips the vocabulary head.
    if batched and not prompt:
        launches["q4"] += batches * counts["q4"]
    if selection and not prompt:
        launches = {kind: 2 * count for kind, count in launches.items()}
    total = sum(launches.values())
    if prompt:
        fields = dict(projections=steps * (7 * layers + 1), launches=total)
    else:
        fields = dict(completed=total)
    fields.update((kind, n) for kind, n in launches.items() if prompt or kind != "q8")
    if resident:
        fields.update(uploads=0 if prompt in ("girl", "ice") else tiles,
                      bytes=0 if prompt in ("girl", "ice") else size)
        if prompt and batched:
            fields.update(batches=batches, rows=rows)
        if not prompt:
            fields.update(hits=total if decoder or layers >= 24 else total - tiles, releases=1)
            if launches.get("q8"):
                fields["q8_0"] = launches["q8"]
    return " ".join(f"{k}={v}" for k, v in fields.items())


class Sample(NamedTuple):
    text: str
    ids: str
    first_ns: int
    total_ns: int
    max_abs: float
    prefill_ns: int = 0
    batches: int = 0
    selected_ns: int = 0
    selected_first_ns: int = 0
    selected_prefill_ns: int = 0


def check_device(path, log, layers, resident, decoder=False, batched=False, selection=False, wide=False):
    decoder = decoder or layers >= 24 or "[NV-GSP] decoder " in log
    if decoder and not resident:
        raise ValueError(f"{path}: missing decoder residency counters")
    drained = "[NV-GSP] inference drained " + gpu_counters(layers, resident, decoder=decoder,
                                                          batched=batched, selection=selection, wide=wide)
    if re.findall(r"\[NV-GSP\] inference (?:drained|incomplete).*", log) != [drained]:
        raise ValueError(f"{path}: expected {drained}")
    # Count the actual copy submissions independently of the cache counters.
    # Only the projection-only backend copies activations for every grid.
    arena = video_bytes(log)
    tiled = arena in PACKED_ARENAS
    width = prompt_width(log, wide) if batched else (512 if tiled else 8)
    counts, _, chunks = plan(layers, resident, aligned_q8=width == 512)
    steps = sum(calls(layers).values())
    step_records = []
    compute = []
    if decoder:
        current = tiled or wide or "[NV-GSP] programs " in log
        if current:
            step_records.extend(program_records(layers, counts, arena))
        dim = SHAPES[layers][0][1]
        norms = (dim + 1) * (2 * layers + 1) * 4
        qwen = layers >= 24
        head = {24: 64, 28: 128}.get(layers, dim // layers)
        bias = layers * (dim + 4 * head) * 4 if qwen else 0
        logits = 4 * (151936 if qwen else 32000)
        row = (dim + head) * 4
        work = None
        if batched:
            lengths = [n - 32 for n in calls(layers).values()]
            rows = sum(lengths)
            steps -= rows
            if selection:
                lengths *= 2
                rows *= 2
            body, _ = projection_grids(layers, counts, width)
            work = prompt_work(layers, lengths, body, width=width, tensor="[NV-GSP] tmma " in log)
            step_records.extend(work.dispatch)
            step_records.append(f"[NV-GSP] prefill batches={work.batches} rows={rows} "
                                f"projections={work.batches * counts['q4']} auxiliary={work.auxiliary} "
                                f"input={rows*row}")
        # Selection repeats both prompts on fresh sequences using the
        # same uploaded weights. Only the baseline reads the entire head.
        sequences = 4 if selection else 2
        selected = steps if selection else 0
        if selection:
            step_records.append(f"[NV-GSP] selection steps={steps} grids={steps*2} readback={steps*16}")
        reads = (logits + 8 + 49151) // 49152
        # The larger 1488 MiB decoder arena includes a third code upload
        # even when the model uses the original Llama kernels.
        large_arena = selection or arena in (1488 << 20, 1568 << 20)
        copies = (program_copies(arena) if current else 3 if large_arena else 2) + reads + chunks
        copies += sequences * ((norms + 49151) // 49152 + (bias + 49151) // 49152)
        copies += (1 + reads) * steps + 2 * selected
        fences = copies + 2 * (steps + selected)
        if work:
            copies += work.copies
            fences += work.fences
        first = counts["q4"] if batched else sum(counts.values())
        checkpoint = (f"[NV-GSP] inference completed={first} q4={counts['q4']} fp32={counts['fp32']} "
                      f"q4k={counts['q4k']} q6k={0 if batched else counts['q6k']}")
        if qwen and not batched:
            checkpoint += f" q8_0={counts['q8']}"
        if re.findall(r"\[NV-GSP\] inference completed=.*", log) != [checkpoint]:
            raise ValueError(f"{path}: expected {checkpoint}")
        auxiliary = decode_aux(layers, tiled)
        marker = (f"[NV-GSP] decoder steps={steps + selected} sequences={sequences} auxiliary={(steps+selected) * auxiliary} "
                  f"input={(steps + selected) * row} logits={steps * logits} norms={sequences*norms}")
        if bias:
            marker += f" biases={sequences*bias}"
        step_records.append(marker)
        if re.findall(r"\[NV-GSP\] (?:programs|tiled|tmma|flash|attention|prefill|selection|decoder) .*", log) != step_records:
            raise ValueError(f"{path}: expected {' then '.join(step_records)}")
        if current:
            actual = compute_work(layers, counts, width, work.batches if work else 0,
                                  steps+selected, selected, tiled=tiled)
            compute.append(actual.record)
        if re.findall(r"\[NV-GSP\] compute batches=.*", log) != compute:
            raise ValueError(f"{path}: incorrect compute submissions, expected {compute}")
        if tiled:
            ring = math_record(actual.grids, counts["q4"] if qwen else 0)
            if re.findall(r"\[NV-GSP\] math drained .*", log) != [ring]:
                raise ValueError(f"{path}: expected {ring}")
            compute.append(ring)
    else:
        grids = sum(counts.values()) * steps
        copies = 1 + 2 * grids + chunks * (1 if resident else steps)
        fences = copies + grids
        first = 1
    expected = (f"[NV-GSP] live drained bursts=0 issued={copies} retired={copies} "
                f"fences={fences} bytes=0")
    if re.findall(r"\[NV-GSP\] live drained .*", log) != [expected]:
        raise ValueError(f"{path}: expected {expected}")
    start = 0
    for marker in ("[NV-GSP] inference ready", f"[NV-GSP] inference completed={first} ",
                   "[STORY] PASS", *step_records, drained, expected, *compute, "[NV-GSP] shutdown complete, RISC-V halted",
                   "[AEGIS] System halted."):
        pos = log.find(marker, start)
        if pos < 0:
            raise ValueError(f"{path}: missing or out of order {marker}")
        start = pos + len(marker)


def read_run(path, gpu=False, resident=False, decoder=False, batched=False, selection=False, wide=False):
    """Require GPU records when requested. Resident runs also prove tile reuse."""
    log = path.read_text(errors="replace")
    records = re.findall(r"\[STORY\] (.*)", log)
    selection = selection or "[NV-GSP] selection " in log or any(" selected=" in r for r in records)
    wide = wide or "[NV-GSP] flash " in log
    batched = batched or selection or wide
    decoder = decoder or batched
    resident = resident or decoder
    gpu = gpu or resident
    if not records or records[-1] != "PASS" or "PANIC" in log:
        raise ValueError(f"{path}: expected one successful storytest run")
    if not re.search(r"^login:", log, re.M) or "[AEGIS] System halted." not in log:
        raise ValueError(f"{path}: missing login or clean halt")
    header = re.fullmatch(r"layers=(6|8|12|24|28) heads=(\d+) vocab=(\d+) backend=(avx512|avx2|scalar) threads=4",
                          records[0])
    if not header:
        raise ValueError(f"{path}: unexpected configuration {records[0]}")
    layers, heads, vocab = map(int, header.groups()[:3])
    qwen = layers >= 24
    if (heads, vocab) != (({24: 14, 28: 12}[layers], 151936) if qwen else (layers, 32000)):
        raise ValueError(f"{path}: unexpected head or vocabulary count")
    if len(records) != 8 + 2 * gpu + 2 * qwen + 2 * selection:
        raise ValueError(f"{path}: incomplete or duplicate storytest records")
    if gpu:
        if resident and " uploads=" not in records[1]:
            raise ValueError(f"{path}: missing GPU residency counters")
        resident = " uploads=" in records[1]
        batched = batched or "[NV-GSP] prefill " in log or " batches=" in records[1]
        check_device(path, log, layers, resident, decoder, batched, selection, wide)

    samples = {}
    lines = iter(records[1:-1])
    for name, steps in calls(layers).items():
        if gpu:
            want = f"{name} GPU " + gpu_counters(layers, resident, name, batched=batched, wide=wide)
            if next(lines) != want:
                raise ValueError(f"{path}: expected {want}")
        prefill_ns = 0
        if qwen:
            pre = re.fullmatch(rf"{name} prefill={steps-32} prefill_ns=(\d+) tokens=(\d+(?:,\d+){{31}})",
                               next(lines))
            if not pre or not int(pre[1]) or max(map(int, pre[2].split(","))) >= vocab:
                raise ValueError(f"{path}: invalid {name} prompt or token sequence")
            prefill_ns = int(pre[1])
        timing, text, check = next(lines), next(lines), next(lines)
        times = re.fullmatch(rf"{name} first=(\d+) steps=32 first_ns=(\d+) total_ns=(\d+)", timing)
        if not times or not 0 < int(times[2]) < int(times[3]):
            raise ValueError(f"{path}: invalid {name} timing")
        scores = re.fullmatch(rf"{name} verified={8*vocab} max_abs=(\d+\.\d+) ids=(\d+(?:,\d+){{7}})", check)
        if (not scores or float(scores[1]) > 0.0002 or scores[2].split(",")[0] != times[1]
                or max(map(int, scores[2].split(","))) >= vocab):
            raise ValueError(f"{path}: invalid {name} score check")
        if not text.startswith(f"{name} text=") or not text.partition("=")[2].strip():
            raise ValueError(f"{path}: missing {name} text")
        if qwen and not pre[2].startswith(scores[2] + ","):
            raise ValueError(f"{path}: inconsistent {name} winners")
        chosen = first_chosen = warm = 0
        if selection:
            repeat = re.fullmatch(rf"{name} matched=32 selected=32 prefill_ns=(\d+) first_ns=(\d+) total_ns=(\d+)",
                                  next(lines))
            if not repeat or not int(repeat[1]) or not 0 < int(repeat[2]) < int(repeat[3]):
                raise ValueError(f"{path}: missing or invalid {name} selection replay")
            warm, first_chosen, chosen = map(int, repeat.groups())
        samples[name] = Sample(text.partition("=")[2], pre[2] if qwen else scores[2], int(times[2]),
                               int(times[3]), float(scores[1]), prefill_ns, prefill(name, wide)[0] if batched else 0,
                               chosen, first_chosen, warm)
    return layers, header[4], resident, samples
