"""Model-free regression for six timed requests, their tokens and GPU work."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
from tempfile import TemporaryDirectory

from hashlib import sha256
from unittest.mock import patch
from verify_latency import compare, fishbowl


# Independent totals for the prompt widths. Keep the fixtures separate
# from dispatch() so that a change in accounting cannot update both sides.
def boot(layers, width, *, tiled=False):
    small = layers == 24
    wide = width > 8
    tables = ""
    tiles, size, body = (310, 345920512, 240) if small else (540, 928424448, 448)
    if small:
        pre_input, aux, inputs, norms, biases = 49105920, 28769, 618240, 1054872, 663552
        q6, q8 = 0, " q8_0=11270"
    else:
        pre_input, aux, inputs, norms, biases = 85116928, 33537, 1071616, 2102616, 1376256
        q6, q8 = 14812, ""
    if width == 512:
        # The two long prompts each use four full groups and a 198-row
        # tail. All 29 batches run five physical projections per layer.
        tables = ("[NV-GSP] native tables ready host=924495872 video=10915217408 "
                  "directory=12559450112 instance=12559384576\n")
        total, q4, pre_aux, issued, fences, wraps = ((56870, 45600, 5568, 8610, 8935, 112) if small
                                                    else (99932, 85120, 6496, 21299, 21624, 131))
        batches, split = 29, 65
        dispatch = ("[NV-GSP] programs count=21 transfers=4\n"
                    f"[NV-GSP] tmma batches=29 rows=12788 grids={3480 if small else 4060}\n"
                    f"[NV-GSP] flash batches=29 rows=12788 grids={87*layers}")
        compute = ("[NV-GSP] compute batches=4178 grids=57620 waits=53442\n" if small else
                   "[NV-GSP] compute batches=4909 grids=67116 waits=62207\n")
        if tiled:
            # Same 29 prefix chains and 161 score chains. Packing each Q4
            # tile affects ring wraps alone, observable on the larger model.
            tables = tables.replace("video=10915217408", "video=9841475584")
            dispatch = dispatch.replace("count=21 transfers=4", f"count=22 transfers=4\n[NV-GSP] tiled weights={body}")
            aux, wraps = (21041, 97) if small else (24521, 114)
            compute = ("[NV-GSP] compute batches=3695 grids=49892 waits=46197\n" if small else
                       "[NV-GSP] compute batches=4265 grids=58100 waits=53835\n")
    elif wide:
        total, q4, pre_aux, issued, fences, wraps = ((98630, 87360, 38976, 8563, 9088, 325) if small
                                                    else (177884, 163072, 45472, 21347, 21674, 502))
        batches, split = 203, 65
        dispatch = ("[NV-GSP] programs count=21 transfers=4\n"
                    f"[NV-GSP] tmma batches=201 rows=12776 grids={201*body}\n"
                    f"[NV-GSP] flash batches=203 rows=12788 grids={609*layers}")
        compute = ("[NV-GSP] compute batches=12058 grids=166697 waits=154639\n" if small else
                   "[NV-GSP] compute batches=18407 grids=257215 waits=238808\n")
    else:
        total, q4, pre_aux, issued, fences, wraps = ((434150, 422880, 823488, 9162, 11085, 2513) if small
                                                    else (804188, 789376, 960736, 22743, 23071, 3513))
        batches, split = 1601, 11983
        dispatch = f"[NV-GSP] tmma batches=1595 rows=12760 grids={1595*body}"
        compute = ""
    # The median need not be the middle sample or the mean. The final
    # request has one position left and cannot produce a decode rate.
    long_ids = ",".join(map(str, range(32)))
    short_ids = ",".join(map(str, range(64, 96)))
    first = (500, 9, 30, 8, 350, 700) if wide else (800, 20, 11, 18, 600, 2100)
    rest = (155, 124, 155, 310, 155, 0) if wide else (310, 620, 310, 155, 310, 0)
    requests = []
    for i, label in enumerate(("cold", "short", "short", "short", "warm", "limit")):
        n, ids = ((8192, "151935") if label == "limit" else
                  (36, short_ids) if label == "short" else (2247, long_ids))
        requests.append(f"[TTFT] {label} n={n} uploads={tiles if i == 0 else 0} prefix_ns=4000000 "
                        f"first_ns={first[i]*1000000} rest_ns={rest[i]*1000000} ids={ids}")
    samples = "\n".join(requests)
    return f"""[BOOT] protocol: Limine
{tables}[NV-GSP] inference ready
login:
[TTFT] layers={layers} batch={width}
[NV-GSP] inference completed={body} q4={body} fp32=0 q4k=0 q6k=0
{samples}
[STORY] PASS
[POWER] begin shutdown
[POWER] all children reaped
[POWER] synced; requesting shutdown attempt=1
[NV-GSP] live stop requested
{dispatch}
[NV-GSP] attention split_rows={split} merge_grids={split*layers}
[NV-GSP] prefill batches={batches} rows=12788 projections={body*batches} auxiliary={pre_aux} input={pre_input}
[NV-GSP] selection steps=161 grids=322 readback=2576
[NV-GSP] decoder steps=161 sequences=6 auxiliary={aux} input={inputs} logits=0 norms={norms} biases={biases}
[NV-GSP] inference drained completed={total} q4={q4} fp32=0 q4k=0 q6k={q6} uploads={tiles} bytes={size} hits={total} releases=1{q8}
[NV-GSP] live drained bursts=0 issued={issued} retired={issued} fences={fences} bytes=0
[NV-GSP] channel teardown verified
{compute}[NV-GSP] math drained issued=0 retired=0 wraps={wraps} fadd=00000000 matmul=00000000
[NV-GSP] channel teardown verified
[NV-GSP] native copy teardown verified
[NV-GSP] RM cycle verified
[NV-GSP] unload acknowledged
[NV-GSP] shutdown complete, RISC-V halted CPUCTL=00000410
[AEGIS] System halted.
"""


def check(old, new, reject=False):
    before.write_text(old)
    after.write_text(new)
    output = StringIO()
    with redirect_stdout(output):
        try:
            compare(before, after)
        except ValueError:
            if not reject:
                raise
            assert not output.getvalue(), "reported timings before validation"
            return
    if reject:
        raise AssertionError("accepted invalid latency evidence")
    return " ".join(output.getvalue().split())


with TemporaryDirectory() as directory:
    before, after = (Path(directory) / name for name in ("before", "after"))
    for layers in (24, 28):
        old, new, joined = (boot(layers, w) for w in (8, 64, 512))
        report = check(old, new)
        assert "161 matching predictions" in report
        assert "2247 cold 800.00 → 500.00 1.60× 100.00 → 200.00" in report
        assert "36 warm median 18.00 → 9.00 2.00× 100.00 → 200.00" in report
        assert "2247 warm 600.00 → 350.00 1.71×" in report
        assert "8192 warm 2100.00 → 700.00 3.00× context full" in report
        check(new, old, reject=True)
        check(old, boot(28 if layers == 24 else 24, 64), reject=True)
        assert "161 matching predictions" in check(new, joined)
        check(joined, new, reject=True)
        check(joined, joined, reject=True)
        check(joined, "[BOOT] repeated log\n" + joined, reject=True)
        slower = joined.replace("first_ns=350000000 ", "first_ns=700000000 ")
        assert "2247 warm 350.00 → 700.00 0.50×" in check(joined, slower)
        check(joined, slower.replace("ids=151935", "ids=151934"), reject=True)
        for a, b in (("batch=512", "batch=64"), ("instance=12559384576", "instance=12475498496"),
                    ("rows=12788 grids=", "rows=12788 grids=9"), ("wraps=", "wraps=1"),
                    ("projections=", "projections=9"), ("compute batches=", "compute batches=9"),
                    ("issued=", "issued=9"), ("fences=", "fences=1"), ("waits=", "waits=9"),
                    ("ids=151935", "ids=151934")):
            assert a in joined
            check(new, joined.replace(a, b, 1), reject=True)
        tiled = boot(layers, 512, tiled=True).replace("first_ns=350000000 ", "first_ns=175000000 ")
        assert "2247 warm 350.00 → 175.00 2.00×" in check(joined, tiled)
        expanded = (tiled.replace("video=9841475584", "video=3264806912")
                    .replace("first_ns=175000000 ", "first_ns=87500000 "))
        assert "2247 warm 175.00 → 87.50 2.00×" in check(tiled, expanded)
        check(tiled, expanded.replace("count=22", "count=21"), reject=True)
        dual = (tiled.replace("video=9841475584", "video=6016270336")
                .replace("count=22 transfers=4", "count=25 transfers=5")
                .replace("issued=8610 retired=8610 fences=8935", "issued=8611 retired=8611 fences=8936")
                .replace("issued=21299 retired=21299 fences=21624", "issued=21300 retired=21300 fences=21625")
                .replace("first_ns=175000000 ", "first_ns=87500000 "))
        assert "2247 warm 175.00 → 87.50 2.00×" in check(tiled, dual)
        for a, b in (("count=25", "count=22"), ("transfers=5", "transfers=4"),
                     ("video=6016270336", "video=3264806912"), ("weights=", "weights=1"),
                     ("issued=", "issued=9"), ("fences=", "fences=9")):
            assert a in dual
            check(tiled, dual.replace(a, b, 1), reject=True)
        pack = f"[NV-GSP] tiled weights={240 if layers == 24 else 448}\n"
        for a, b in (("video=9841475584", "video=10915217408"), ("count=22", "count=21"),
                     (pack, ""), (pack, pack*2), (pack, pack.replace("weights=", "weights=1")),
                     (pack + "[NV-GSP] tmma ", "[NV-GSP] tmma " + pack),
                     ("sequences=6 auxiliary=", "sequences=6 auxiliary=9"),
                     ("compute batches=", "compute batches=1"), ("waits=", "waits=9"),
                     ("issued=", "issued=9"), ("wraps=", "wraps=9")):
            assert a in tiled
            check(joined, tiled.replace(a, b, 1), reject=True)
        if layers == 28:
            check(joined, tiled.replace("wraps=114", "wraps=113"), reject=True)
        # Both boots must repeat the same prompt consistently. Changing
        # every copy of a token still has to fail the cross-boot check.
        for a, b in ((",30,31\n", ",30,32\n"), ("ids=64,65", "ids=64,66")):
            check(old.replace(a, b, 1), new.replace(a, b, 1), reject=True)
            check(old, new.replace(a, b), reject=True)
        check(old, new.replace("prefix_ns=4000000", "prefix_ns=500000000", 1), reject=True)
        check(old, new.replace("rest_ns=155000000", "rest_ns=0", 1), reject=True)
        for bad in (old, new):
            for a, b in (
                ("[BOOT] protocol:", ""), ("cold n=2247", "cold n=2248"), ("warm n=2247 uploads=0", "warm n=2247 uploads=1"),
                ("short n=36", "warm n=36"), ("prefix_ns=4000000", "prefix_ns=0"),
                ("first_ns=", "first_ns=18446744073709551616"), ("rest_ns=0", "rest_ns=1"),
                ("ids=0,1,", "ids=1,"), ("ids=64,65", "ids=64,66"),
                ("ids=151935", "ids=151936"), ("ids=151935", "ids=151934"), ("ids=151935", "ids=1,2"),
                ("steps=161", "steps=160"), ("readback=2576", "readback=2577"), ("logits=0", "logits=4"),
                ("sequences=6", "sequences=5"), ("fences=", "fences=9"), ("releases=1", "releases=0"),
                ("attention split_rows=", "attention split_rows=1"), ("inference completed=", "inference completed=1"),
                ("[STORY] PASS", "[STORY] FAIL"), ("[POWER] all children reaped", ""),
                ("RM cycle verified", "RM cycle unconfirmed"), ("unload acknowledged", "unload failed"),
                ("[AEGIS] System halted.", ""), ("[NV-GSP] inference ready", "PANIC\n[NV-GSP] inference ready"),
            ):
                assert a in bad
                changed = bad.replace(a, b, 1)
                if bad == old:
                    check(changed, new, reject=True)
                else:
                    check(old, changed, reject=True)
        for a, b in (("programs count=21", "programs count=20"), ("tmma batches=201", "tmma batches=203"),
                     ("rows=12776", "rows=12788"), ("flash batches=203", "flash batches=201"),
                     ("compute batches=", "compute batches=9"), ("waits=", "waits=9")):
            assert a in new
            check(old, new.replace(a, b, 1), reject=True)

    # A synthetic reference makes one result exactly 75% in each
    # direction. A bad prediction must prevent *all* reporting.
    ids = list(range(32)) + list(range(64, 96))*3 + list(range(32)) + [151935]
    digest = sha256(b"".join(t.to_bytes(4, "little") for t in ids)).hexdigest()
    fixture = ([(6.75, 200 / .75), (175, 400), (700, None)], digest)
    with patch("verify_latency.FISHBOWL", {24: fixture, 28: fixture}):
        before.write_text(boot(24, 512))
        after.write_text(boot(28, 512))
        result = StringIO()
        with redirect_stdout(result):
            fishbowl([before, after])
        summary = " ".join(result.getvalue().split())
        assert "0.5B 36 ms 9.000 6.750 9.000 75.00%" in summary
        assert "1.5B 36 tok/s 200.000 266.667 200.000 75.00%" in summary
        assert "6/10 targets met" in summary and "8192 tok/s" not in summary
        small2 = Path(directory) / "small2"
        large2 = Path(directory) / "large2"
        for path, layers in ((small2, 24), (large2, 28)):
            path.write_text(boot(layers, 512).replace("first_ns=350000000 ", "first_ns=700000000 "))
        four = [before, after, large2, small2]
        result = StringIO()
        with redirect_stdout(result):
            fishbowl(four)
        summary = " ".join(result.getvalue().split())
        assert "0.5B 2247 ms 525.000" in summary and "across 4 boots" in summary
        # Keep the counts balanced, with new paths and differing boot messages.
        # Replaying just one model's timings must invalidate the entire set.
        small2.write_text("[BOOT] copy\n" + before.read_text())
        for paths, second in ((four, boot(28, 512)),
                              ([before], boot(28, 512)), ([before, before], boot(28, 512)),
                              ([before, after], boot(28, 64)),
                              ([before, after], boot(28, 512, tiled=True)),
                              ([before, after], boot(28, 512).replace("ids=64,65", "ids=64,66"))):
            after.write_text(second)
            result = StringIO()
            with redirect_stdout(result):
                try:
                    fishbowl(paths)
                except ValueError:
                    assert not result.getvalue()
                else:
                    raise AssertionError("accepted invalid Linux comparison")
        before.write_text(boot(24, 512, tiled=True))
        after.write_text(boot(28, 512, tiled=True))
        result = StringIO()
        with redirect_stdout(result):
            fishbowl([before, after])
        assert "6/10 targets met" in result.getvalue()
        # Packed and expanded weights have identical launch counts. Keep
        # their latency samples separate even when both pass dispatch checks.
        after.write_text(after.read_text().replace("video=9841475584", "video=3264806912"))
        try:
            fishbowl([before, after])
        except ValueError as exc:
            assert "one driver generation" in str(exc)
        else:
            raise AssertionError("combined packed and expanded boots")
        before.write_text(before.read_text().replace("video=9841475584", "video=3264806912"))
        result = StringIO()
        with redirect_stdout(result):
            fishbowl([before, after])
        assert "6/10 targets met" in result.getvalue()

print("PASS 8/64/512-row latency, tiled weights, 161 predictions, request timing, dispatch and teardown")
