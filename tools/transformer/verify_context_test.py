"""Model-free checks for before/after attention timing and independent CPU agreement."""
from contextlib import redirect_stdout
from io import StringIO

from verify_context import compare


# Counts from the 0.5B boot, with synthetic timings chosen to distinguish
# ratios of sums from averages of ratios. The first checkpoint slows down.
positions = """[CONTEXT] position=2048 winner=23 score=18 probe0=5 probe1=9 probe2=-2 prefill_ns=10000000000 step_ns=5000000
[CONTEXT] position=2049 winner=24 step_ns=25000000
[CONTEXT] position=4096 winner=21 score=20 probe0=7 probe1=8 probe2=-3 prefill_ns=20000000000 step_ns=50000000
[CONTEXT] position=4097 winner=22 step_ns=40000000
[CONTEXT] position=8192 winner=17 score=19 probe0=4 probe1=6 probe2=-2 prefill_ns=40000000000 step_ns=80000000"""
cpu = f"""[CONTEXT] layers=24 context=8192 backend=cpu
{positions}
[CONTEXT] limit=8192 batches=0 rows=8187 scores=5 selected=0 uploads=0 bytes=0
[STORY] PASS
"""
stop = """[POWER] begin shutdown
[POWER] all children reaped
[POWER] synced; requesting shutdown attempt=1"""
halt = "[AEGIS] System halted."
guest = f"[BOOT] protocol: Limine\nlogin:\n{cpu}{stop}\n{halt}\n"
before = f"""[NV-GSP] inference ready
login:
[CONTEXT] layers=24 context=8192 backend=gpu
[NV-GSP] inference completed=240 q4=240 fp32=0 q4k=0 q6k=0
{positions}
[CONTEXT] limit=8192 batches=1024 rows=8187 scores=3 selected=2 uploads=310 bytes=345920512
[STORY] PASS
{stop}
[NV-GSP] live stop requested
[NV-GSP] prefill batches=1024 rows=8187 projections=245760 auxiliary=343944 input=31438080
[NV-GSP] selection steps=2 grids=4 readback=32
[NV-GSP] decoder steps=5 sequences=1 auxiliary=845 input=19200 logits=1823232 norms=175812 biases=110592
[NV-GSP] inference drained completed=247310 q4=246960 fp32=0 q4k=0 q6k=0 uploads=310 bytes=345920512 hits=247310 releases=1 q8_0=350
[NV-GSP] live drained bursts=0 issued=8274 retired=8274 fences=9308 bytes=0
[NV-GSP] channel teardown verified
[NV-GSP] math drained issued=0 retired=0 wraps=1156 fadd=00000000 matmul=00000000
[NV-GSP] channel teardown verified
[NV-GSP] native copy teardown verified
[NV-GSP] RM cycle verified
[NV-GSP] unload acknowledged
[NV-GSP] shutdown complete, RISC-V halted CPUCTL=00000410
{halt}
"""
attention = "[NV-GSP] attention split_rows=7937 merge_grids=190488\n"
after = (before.replace("[NV-GSP] prefill", attention + "[NV-GSP] prefill")
         .replace("auxiliary=343944", "auxiliary=534312")
         .replace("auxiliary=845", "auxiliary=965")
         .replace("wraps=1156", "wraps=1528")
         .replace("prefill_ns=10000000000", "prefill_ns=5000000000")
         .replace("prefill_ns=20000000000", "prefill_ns=5000000000")
         .replace("prefill_ns=40000000000", "prefill_ns=10000000000")
         .replace("step_ns=5000000\n", "step_ns=10000000\n")
         .replace("step_ns=80000000", "step_ns=25000000"))


def run(*logs, reject=False, tensor=False, wide=False):
    output = StringIO()
    with redirect_stdout(output):
        try:
            compare(*logs, tensor=tensor, wide=wide)
        except ValueError:
            if not reject:
                raise
            assert not output.getvalue(), "reported a speedup before validating both GPU boots"
            return
    if reject:
        raise AssertionError("accepted incorrect context evidence")
    assert "PASS" in output.getvalue()
    return " ".join(output.getvalue().split())


run(guest, before)
run(cpu, after)
report = run(cpu, before.replace("probe1=9", "probe1=8.996"), after.replace("probe1=9", "probe1=9.004"))
assert "Prefix 2050–4095 20000.00 20000.00 5000.00 4.00×" in report
assert "Scores 2048 5.00 5.00 10.00 0.50×" in report
assert "Select 4097 40.00 40.00 40.00 1.00×" in report
assert "All prefix rows 70000.00 70000.00 20000.00 3.50×" in report
assert "All checkpoints 200.00 200.00 150.00 1.33×" in report
assert "All timed work 70200.00 70200.00 20150.00 3.48×" in report
assert "116.96 → 409.35 rows/s" in report
run(cpu, before, before, reject=True)
run(cpu, after, after, reject=True)
run(cpu, after, before, reject=True)
run(cpu.replace("layers=24", "layers=28"), before, after, reject=True)
run(guest.replace(stop, ""), before, after, reject=True)
run(cpu, before.replace("probe0=4", "probe0=4.01"), after.replace("probe0=4", "probe0=4.01"), reject=True)
for old, new in (
    ("winner=22", "winner=21"), ("score=18", "score=18.006"), ("probe2=-3", "probe2=nan"),
    ("probe0=4", "probe0=4.02"), ("position=4097", "position=4096"), ("step_ns=25000000", "step_ns=0"),
    ("prefill_ns=1", "prefill_ns=99999999999999999"),
    ("rows=8187", "rows=8186"), ("readback=32", "readback=16"), ("hits=247310", "hits=247309"),
    ("releases=1", "releases=0"), ("fences=9308", "fences=9309"), ("logits=1823232", "logits=0"),
    ("channel teardown verified", "channel teardown unconfirmed"), ("RM cycle verified", "RM cycle unconfirmed"),
    (stop, ""), ("[NV-GSP] unload acknowledged", ""), (halt, ""), (halt, halt + "\n" + halt),
):
    assert old in before and old in after
    run(cpu, before.replace(old, new, 1), after, reject=True)
    run(cpu, before, after.replace(old, new, 1), reject=True)
for old, new in (
    (attention, ""), (attention, attention * 2), ("split_rows=7937", "split_rows=7936"),
    ("merge_grids=190488", "merge_grids=190489"), ("auxiliary=965", "auxiliary=845"),
    ("auxiliary=534312", "auxiliary=343944"), ("wraps=1528", "wraps=1156"),
):
    assert old in after
    run(cpu, before, after.replace(old, new, 1), reject=True)

# Three tails leave only 1021 of 1024 prefill batches eligible. A single
# trace must establish both Tensor Core dispatch and parallel attention.
tmma = "[NV-GSP] tmma batches=1021 rows=8168 grids=245040\n"
accelerated = (after.replace(attention, tmma + attention)
               .replace("probe1=9", "probe1=9.003")
               .replace("score=18", "score=18.004")
               .replace("prefill_ns=10000000000", "prefill_ns=5000000000"))
single = run(guest, accelerated, tensor=True)
assert "RMS error against CPU 0.0014433757" in single
assert "max abs error 0.004" in single
report = run(cpu, after, accelerated, tensor=True)
assert "Tensor Core prefill 1021 batches, 8168 rows, 245040 grids and 19 FP32 tail rows" in report
assert "All prefix rows 70000.00 20000.00 15000.00 1.33×" in report
assert "RMS errors against CPU 0 → 0.0014433757" in report
assert "max abs errors 0 and 0.004" in report
run(cpu, accelerated, reject=True)
run(cpu, before, accelerated, reject=True)
run(cpu, before, accelerated, tensor=True, reject=True)
run(cpu, accelerated, after, tensor=True, reject=True)
run(cpu, accelerated, accelerated, tensor=True, reject=True)
run(cpu, after.replace("probe2=-3", "probe2=-3.006"), accelerated, tensor=True, reject=True)
for old, new in (
    (tmma, ""), (tmma, tmma * 2), (tmma + attention, attention + tmma), (attention, ""),
    ("batches=1021", "batches=1024"), ("rows=8168", "rows=8187"), ("grids=245040", "grids=245760"),
    ("wraps=1528", "wraps=1529"), ("issued=8274", "issued=8275"), ("hits=247310", "hits=247309"),
    ("winner=24", "winner=25"), ("probe0=4", "probe0=4.0051"), ("score=20", "score=nan"),
    ("RM cycle verified", "RM cycle unconfirmed"), (halt, ""),
):
    assert old in accelerated
    changed = accelerated.replace(old, new, 1)
    run(cpu, changed, tensor=True, reject=True)
    run(cpu, after, changed, tensor=True, reject=True)

# 125 full batches and three masked tails (63, 62 and 62 rows). Only the
# five scored steps still use split attention. No prefill rows use FP32.
wide_dispatch = """[NV-GSP] programs count=21 transfers=4
[NV-GSP] tmma batches=128 rows=8187 grids=30720
[NV-GSP] flash batches=128 rows=8187 grids=9216
[NV-GSP] attention split_rows=5 merge_grids=120
"""
compute = "[NV-GSP] compute batches=4150 grids=57815 waits=53665\n"
wide_run = (accelerated.replace(tmma + attention, wide_dispatch)
            .replace("batches=1024", "batches=128")
            .replace("projections=245760 auxiliary=534312", "projections=30720 auxiliary=24576")
            .replace("247310", "32270").replace("q4=246960", "q4=31920")
            .replace("issued=8274 retired=8274 fences=9308", "issued=7891 retired=7891 fences=8029")
            .replace("[NV-GSP] math drained", compute + "[NV-GSP] math drained")
            .replace("wraps=1528", "wraps=112"))
run(guest, wide_run, wide=True)
report = run(cpu, accelerated, wide_run, wide=True)
assert "64-row flash prefill" in report and "128 batches, 8187 rows, 30720 grids and 0 FP32 tail rows" in report
run(cpu, accelerated, accelerated, wide=True, reject=True)
run(cpu, after, wide_run, wide=True, reject=True)
run(cpu, wide_run, wide_run, wide=True, reject=True)
run(cpu, wide_run, tensor=True, reject=True)
for old, new in (
    ("transfers=4", "transfers=3"), ("rows=8187 grids=30720", "rows=8000 grids=30000"),
    ("flash batches=128", "flash batches=127"), ("grids=9216", "grids=3072"),
    ("split_rows=5", "split_rows=7937"), ("auxiliary=24576", "auxiliary=24577"),
    ("issued=7891", "issued=7890"), ("fences=8029", "fences=8030"),
    (compute, ""), (compute, compute * 2), ("batches=4150", "batches=4149"),
    ("grids=57815", "grids=57814"), ("waits=53665", "waits=0"),
    ("wraps=112", "wraps=113"), ("winner=22", "winner=23"), ("probe0=4", "probe0=4.006"),
):
    assert old in wide_run
    run(cpu, accelerated, wide_run.replace(old, new, 1), wide=True, reject=True)

# A 512-row driver still sees the same logical tiles. It now submits
# 120 physical projections per prompt batch and 121 per decode.
tables = ("[NV-GSP] native tables ready host=924495872 video=10915217408 "
          "directory=12559450112 instance=12559384576\n")
joined = tables + (wide_run.replace("batches=128", "batches=16")
                   .replace("grids=30720", "grids=1920").replace("grids=9216", "grids=1152")
                   .replace("projections=30720 auxiliary=24576", "projections=3840 auxiliary=3072")
                   .replace("32270", "5390").replace("q4=31920", "q4=5040")
                   .replace("issued=7891 retired=7891 fences=8029", "issued=7928 retired=7928 fences=7938")
                   .replace(compute, "[NV-GSP] compute batches=483 grids=6566 waits=6083\n")
                   .replace("wraps=112", "wraps=12"))
run(guest, joined, wide=True)
report = run(cpu, wide_run, joined, wide=True)
assert "512-row flash prefill" in report and "16 batches, 8187 rows, 1920 grids and 0 FP32 tail rows" in report
run(cpu, joined, joined, wide=True, reject=True)
run(cpu, accelerated, joined, wide=True, reject=True)
for old, new in ((tables, ""), ("grids=1920", "grids=3840"), ("grids=6566", "grids=6911"),
                 ("fences=7938", "fences=7917"), ("wraps=12", "wraps=13"), ("winner=22", "winner=23")):
    assert old in joined
    run(cpu, wide_run, joined.replace(old, new, 1), wide=True, reject=True)

# Five split scores use 240 fewer grids. The 240 once-only pack grids
# stay outside the compute batches, so the number of wraps stays at 12.
pack = "[NV-GSP] tiled weights=240\n"
tiled = (joined.replace("video=10915217408", "video=9841475584")
         .replace("count=21 transfers=4\n", "count=22 transfers=4\n" + pack)
         .replace("auxiliary=965", "auxiliary=725")
         .replace("batches=483 grids=6566 waits=6083", "batches=465 grids=6326 waits=5861")
         .replace("prefill_ns=10000000000", "prefill_ns=7500000000"))
run(cpu, tiled, wide=True)
run(cpu, joined, tiled, wide=True)
expanded = tiled.replace("video=9841475584", "video=3264806912")
run(cpu, expanded, wide=True)
run(cpu, tiled, expanded, wide=True)
for baseline in (joined, expanded):
    run(cpu, baseline, expanded, wide=True, reject=True)
run(cpu, tiled, expanded.replace(pack, ""), wide=True, reject=True)
dual = (tiled.replace("video=9841475584", "video=6016270336")
        .replace("count=22 transfers=4", "count=25 transfers=5")
        .replace("issued=7928 retired=7928 fences=7938", "issued=7929 retired=7929 fences=7939"))
run(cpu, dual, wide=True)
run(cpu, tiled, dual, wide=True)
for old, new in (("count=25", "count=22"), ("transfers=5", "transfers=4"), ("issued=7929", "issued=7928"),
                 ("fences=7939", "fences=7938"), ("weights=240", "weights=480"), ("winner=22", "winner=23")):
    assert old in dual
    run(cpu, tiled, dual.replace(old, new, 1), wide=True, reject=True)
for baseline in (tiled, wide_run, accelerated):
    run(cpu, baseline, tiled, wide=True, reject=True)
for old, new in ((pack, ""), (pack, pack*2), ("weights=240", "weights=310"),
                 ("batches=465", "batches=483"), ("grids=6326", "grids=6566"),
                 ("count=22", "count=21"), ("auxiliary=725", "auxiliary=965"),
                 ("video=9841475584", "video=10915217408"), ("probe0=4", "probe0=4.006")):
    assert old in tiled
    run(cpu, joined, tiled.replace(old, new, 1), wide=True, reject=True)
print("PASS context comparison, attention, Tensor Core, tiled weights, CPU probes and clean shutdown")
