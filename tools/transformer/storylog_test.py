"""Model-free regression for launch counts and measured copy traffic."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
from tempfile import TemporaryDirectory

from compare import compare, selection
from storylog import gpu_counters, read_run
from verify_chat import verify as verify_chat


# Independent totals from the two-prompt 5070 runs.
for layers, grids, uploads, size in ((6, 4020, 60, 40223232),
                                     (8, 4824, 72, 47313920),
                                     (12, 6298, 94, 71281152)):
    record = gpu_counters(layers, True)
    assert record.startswith(f"completed={grids} ")
    assert record.endswith(f"uploads={uploads} bytes={size} hits={grids - uploads} releases=1")

boot = """[NV-GSP] inference ready
login:
[STORY] layers=12 heads=12 vocab=32000 backend=avx512 threads=4
[NV-GSP] inference completed=1 q4=0 fp32=0 q4k=1 q6k=0
[STORY] bos GPU projections=2720 launches=3008 q4=0 fp32=0 q4k=2304 q6k=704 uploads=94 bytes=71281152
[STORY] bos first=1 steps=32 first_ns=10 total_ns=20
[STORY] bos text=first
[STORY] bos verified=256000 max_abs=0.000100 ids=1,2,3,4,5,6,7,8
[STORY] girl GPU projections=2975 launches=3290 q4=0 fp32=0 q4k=2520 q6k=770 uploads=0 bytes=0
[STORY] girl first=2 steps=32 first_ns=2 total_ns=15
[STORY] girl text=second
[STORY] girl verified=256000 max_abs=0.000100 ids=2,3,4,5,6,7,8,9
[STORY] PASS
[NV-GSP] inference drained completed=6298 q4=0 fp32=0 q4k=4824 q6k=1474 uploads=94 bytes=71281152 hits=6204 releases=1
[NV-GSP] live drained bursts=0 issued=14067 retired=14067 fences=20365 bytes=0
[NV-GSP] shutdown complete, RISC-V halted
[AEGIS] System halted.
"""
with TemporaryDirectory() as folder:
    path = Path(folder) / "test.serial"
    path.write_text(boot)
    assert read_run(path, resident=True)[:3] == (12, "avx512", True)
    for old, new in (
        ("first_ns=2", "first_ns=15"), ("uploads=0 bytes=0", "uploads=1 bytes=432"),
        ("hits=6204", "hits=6205"), ("releases=1", "releases=0"),
        ("q4k=2520 q6k=770", "q4k=2521 q6k=769"),
        ("issued=14067 retired=14067 fences=20365", "issued=14068 retired=14068 fences=20366"),
        ("max_abs=0.000100", "max_abs=0.000201"), ("System halted.", "missing shutdown"),
    ):
        assert old in boot
        path.write_text(boot.replace(old, new, 1))
        try:
            read_run(path, resident=True)
        except ValueError:
            continue
        raise AssertionError(f"accepted incorrect evidence for {old}")
    marker = "[NV-GSP] decoder steps=67 sequences=2 auxiliary=4891 input=222976 logits=8576000 norms=153800"
    decoder = (boot.replace("completed=1 q4=0 fp32=0 q4k=1 q6k=0",
                            "completed=94 q4=0 fp32=0 q4k=72 q6k=22")
                   .replace("hits=6204", "hits=6298")
                   .replace("issued=14067 retired=14067 fences=20365",
                            "issued=1747 retired=1747 fences=1881")
                   .replace("[STORY] PASS", "[STORY] PASS\n" + marker))
    path.write_text(decoder)
    assert read_run(path, decoder=True)[:3] == (12, "avx512", True)
    for old, new in (
        (marker, ""), (marker, marker + "\n" + marker),
        ("[STORY] PASS\n" + marker, marker + "\n[STORY] PASS"),
        ("sequences=2", "sequences=1"), ("auxiliary=4891", "auxiliary=4890"),
        ("input=222976", "input=222980"), ("logits=8576000", "logits=8575996"),
        ("norms=153800", "norms=76900"), ("hits=6298", "hits=6204"),
        ("issued=1747 retired=1747 fences=1881", "issued=1748 retired=1748 fences=1882"),
        (decoder, boot),
    ):
        assert old in decoder
        path.write_text(decoder.replace(old, new, 1))
        try:
            read_run(path, decoder=True)
        except ValueError:
            continue
        raise AssertionError(f"accepted incorrect decoder evidence for {old}")
    tokens = ",".join(str(i) for i in range(1, 33))
    qwen = f"""[NV-GSP] inference ready
login:
[STORY] layers=24 heads=14 vocab=151936 backend=avx512 threads=4
[NV-GSP] inference completed=310 q4=240 fp32=0 q4k=0 q6k=0 q8_0=70
[STORY] primes GPU projections=11323 launches=20770 q4=16080 fp32=0 q4k=0 q6k=0 q8=4690 uploads=310 bytes=345920512
[STORY] primes prefill=35 prefill_ns=900 tokens={tokens}
[STORY] primes first=1 steps=32 first_ns=20 total_ns=600
[STORY] primes text=first
[STORY] primes verified=1215488 max_abs=0.000050396 ids=1,2,3,4,5,6,7,8
[STORY] ice GPU projections=11999 launches=22010 q4=17040 fp32=0 q4k=0 q6k=0 q8=4970 uploads=0 bytes=0
[STORY] ice prefill=39 prefill_ns=700 tokens={tokens}
[STORY] ice first=1 steps=32 first_ns=18 total_ns=590
[STORY] ice text=second
[STORY] ice verified=1215488 max_abs=0.000058532 ids=1,2,3,4,5,6,7,8
[STORY] PASS
[NV-GSP] decoder steps=138 sequences=2 auxiliary=23322 input=529920 logits=83868672 norms=351624 biases=221184
[NV-GSP] inference drained completed=42780 q4=33120 fp32=0 q4k=0 q6k=0 uploads=310 bytes=345920512 hits=42780 releases=1 q8_0=9660
[NV-GSP] live drained bursts=0 issued=9142 retired=9142 fences=9418 bytes=0
[NV-GSP] shutdown complete, RISC-V halted
[AEGIS] System halted.
"""
    path.write_text(qwen)
    assert read_run(path, decoder=True)[3]["ice"].ids == tokens
    for old, new in (
        ("heads=14", "heads=24"), ("prefill=39", "prefill=38"),
        ("biases=221184", "biases=0"), ("q8=4690", "q8=0"),
        ("q8_0=9660", "q8_0=9659"), ("verified=1215488", "verified=256000"),
        ("prefill_ns=900", "prefill_ns=0"), (",31,32", ",31"),
        (",31,32", ",31,151936"), ("ids=1,2,", "ids=1,3,"),
    ):
        assert old in qwen
        path.write_text(qwen.replace(old, new, 1))
        try:
            read_run(path, decoder=True)
        except ValueError:
            continue
        raise AssertionError(f"accepted incorrect Qwen evidence for {old}")
    prefill = "[NV-GSP] prefill batches=10 rows=74 projections=2400 auxiliary=3216 input=284160"
    batched = f"""[NV-GSP] inference ready
login:
[STORY] layers=24 heads=14 vocab=151936 backend=avx512 threads=4
[NV-GSP] inference completed=240 q4=240 fp32=0 q4k=0 q6k=0
[STORY] primes GPU projections=5408 launches=9920 q4=7680 fp32=0 q4k=0 q6k=0 q8=2240 uploads=310 bytes=345920512 batches=5 rows=35
[STORY] primes prefill=35 prefill_ns=450 tokens={tokens}
[STORY] primes first=1 steps=32 first_ns=20 total_ns=600
[STORY] primes text=first
[STORY] primes verified=1215488 max_abs=0.000050396 ids=1,2,3,4,5,6,7,8
[STORY] ice GPU projections=5408 launches=9920 q4=7680 fp32=0 q4k=0 q6k=0 q8=2240 uploads=0 bytes=0 batches=5 rows=39
[STORY] ice prefill=39 prefill_ns=175 tokens={tokens}
[STORY] ice first=1 steps=32 first_ns=18 total_ns=590
[STORY] ice text=second
[STORY] ice verified=1215488 max_abs=0.000058532 ids=1,2,3,4,5,6,7,8
[STORY] PASS
{prefill}
[NV-GSP] decoder steps=64 sequences=2 auxiliary=10816 input=245760 logits=38895616 norms=351624 biases=221184
[NV-GSP] inference drained completed=22240 q4=17760 fp32=0 q4k=0 q6k=0 uploads=310 bytes=345920512 hits=22240 releases=1 q8_0=4480
[NV-GSP] live drained bursts=0 issued=8116 retired=8116 fences=8254 bytes=0
[NV-GSP] shutdown complete, RISC-V halted
[AEGIS] System halted.
"""
    path.write_text(batched)
    for options in (dict(gpu=True), dict(decoder=True), dict(batched=True)):
        samples = read_run(path, **options)[3]
        assert samples["primes"].batches == samples["ice"].batches == 5
        assert samples["primes"].ids == samples["ice"].ids == tokens
    baseline = Path(folder) / "before.serial"
    baseline.write_text(qwen)
    output = StringIO()
    with redirect_stdout(output):
        compare(baseline, path, batched=True)
    for evidence in ("2.00×", "4.00×", "42,780 → 22,240", "9,142 → 8,116"):
        assert evidence in output.getvalue()
    for previous in (qwen, decoder):
        path.write_text(previous)
        try:
            read_run(path, batched=True)
        except ValueError:
            continue
        raise AssertionError("accepted run without batched prompt processing")
    for old, new in (
        ("completed=240", "completed=310"), ("q6k=0\n", "q6k=0 q8_0=70\n"),
        ("projections=5408", "projections=11323"), ("launches=9920", "launches=11120"),
        ("q8=2240", "q8=2590"), ("uploads=0 bytes=0", "uploads=310 bytes=345920512"),
        (" batches=5 rows=35", ""), ("rows=35", "rows=40"), ("batches=5 rows=39", "batches=4 rows=39"),
        ("rows=39", "rows=35"), ("prefill=35", "prefill=32"), ("prefill_ns=450", "prefill_ns=0"),
        (prefill, ""), (prefill, prefill + "\n" + prefill),
        ("[STORY] PASS\n" + prefill, prefill + "\n[STORY] PASS"),
        ("batches=10", "batches=9"), ("rows=74", "rows=80"), ("projections=2400", "projections=3100"),
        ("auxiliary=3216", "auxiliary=3360"), ("input=284160", "input=307200"),
        ("steps=64", "steps=138"), ("auxiliary=10816", "auxiliary=14032"), ("logits=38895616", "logits=83868672"),
        ("hits=22240", "hits=19840"), ("q4=17760", "q4=15360"), ("q8_0=4480", "q8_0=5180"),
        ("issued=8116 retired=8116 fences=8254", "issued=8106 retired=8106 fences=8234"),
        ("fences=8254", "fences=8244"),
    ):
        assert old in batched
        path.write_text(batched.replace(old, new, 1))
        try:
            read_run(path, decoder=True)
        except ValueError:
            continue
        raise AssertionError(f"accepted incorrect batched evidence for {old}")

    # Same-boot A/B requires a separate sequence per prompt, while all
    # projection weights are uploaded just once across the four sequences.
    replay = batched
    for name in ("primes", "ice"):
        tag = f"[STORY] {name} verified="
        line = next(row for row in replay.splitlines() if row.startswith(tag))
        replay = replay.replace(line, line + "\n" +
                                f"[STORY] {name} matched=32 selected=32 prefill_ns=123 first_ns=9 total_ns=295")
    replay = replay[:replay.index(prefill)] + """[NV-GSP] prefill batches=20 rows=148 projections=4800 auxiliary=6432 input=568320
[NV-GSP] selection steps=64 grids=128 readback=1024
[NV-GSP] decoder steps=128 sequences=4 auxiliary=21632 input=491520 logits=38895616 norms=703248 biases=442368
[NV-GSP] inference drained completed=44480 q4=35520 fp32=0 q4k=0 q6k=0 uploads=310 bytes=345920512 hits=44480 releases=1 q8_0=8960
[NV-GSP] live drained bursts=0 issued=8269 retired=8269 fences=8545 bytes=0
[NV-GSP] shutdown complete, RISC-V halted
[AEGIS] System halted.
"""
    # The 1.5B model uses 128-wide attention, a Q6_K head and a split
    # transfer for every full eight-row batch.
    large = (replay.replace("layers=24 heads=14", "layers=28 heads=12")
             .replace("completed=240 q4=240", "completed=448 q4=448")
             .replace("projections=5408 launches=9920 q4=7680", "projections=6304 launches=17280 q4=14336")
             .replace("q6k=0 q8=2240", "q6k=2944 q8=0")
             .replace("uploads=310 bytes=345920512", "uploads=540 bytes=928424448")
             .replace("projections=4800 auxiliary=6432 input=568320", "projections=8960 auxiliary=7504 input=985088")
             .replace("auxiliary=21632 input=491520", "auxiliary=25216 input=851968")
             .replace("norms=703248 biases=442368", "norms=1401744 biases=917504")
             .replace("completed=44480 q4=35520 fp32=0 q4k=0 q6k=0", "completed=78080 q4=66304 fp32=0 q4k=0 q6k=11776")
             .replace("hits=44480 releases=1 q8_0=8960", "hits=78080 releases=1")
             .replace("issued=8269 retired=8269 fences=8545", "issued=20259 retired=20259 fences=20519"))
    for fixture, layers in ((replay, 24), (large, 28)):
        path.write_text(fixture)
        assert read_run(path, selection=True)[:3] == (layers, "avx512", True)
        output = StringIO()
        with redirect_stdout(output):
            selection(path)
        assert "(+101.7%)" in output.getvalue()
        marker = f"[NV-GSP] tmma batches=16 rows=128 grids={3840 if layers == 24 else 7168}\n"
        accelerated = fixture.replace("[NV-GSP] prefill ", marker + "[NV-GSP] prefill ")
        path.write_text(accelerated)
        assert read_run(path, selection=True)[:3] == (layers, "avx512", True)
        for bad in (marker * 2, marker.replace("=16", "=20"), marker.replace("=128", "=148"),
                    marker.replace("grids=", "grids=1")):
            path.write_text(accelerated.replace(marker, bad))
            try:
                read_run(path, selection=True)
            except ValueError:
                continue
            raise AssertionError(f"accepted invalid Tensor Core counts {bad}")

        # A 35- or 39-row prompt is now one masked batch. The two full
        # decodes and their two greedy replays each start a fresh sequence.
        path.write_text(accelerated)
        try:
            read_run(path, wide=True)
        except ValueError:
            pass
        else:
            raise AssertionError("accepted 8-row prefill as a 64-row run")
        wide = fixture.replace("batches=5 rows=", "batches=1 rows=")
        trailer = """[NV-GSP] programs count=21 transfers=4
[NV-GSP] tmma batches=4 rows=148 grids=960
[NV-GSP] flash batches=4 rows=148 grids=288
[NV-GSP] prefill batches=4 rows=148 projections=960 auxiliary=768 input=568320
""" if layers == 24 else """[NV-GSP] programs count=21 transfers=4
[NV-GSP] tmma batches=4 rows=148 grids=1792
[NV-GSP] flash batches=4 rows=148 grids=336
[NV-GSP] prefill batches=4 rows=148 projections=1792 auxiliary=896 input=985088
"""
        wide = wide[:wide.index("[NV-GSP] prefill")] + trailer + wide[wide.index("[NV-GSP] selection"):]
        if layers == 24:
            wide = (wide.replace("44480", "40640").replace("q4=35520", "q4=31680")
                    .replace("issued=8269 retired=8269 fences=8545 bytes=0",
                             "issued=8264 retired=8264 fences=8522 bytes=0\n"
                             "[NV-GSP] compute batches=4604 grids=63168 waits=58564"))
        else:
            wide = (wide.replace("78080", "70912").replace("q4=66304", "q4=59136")
                    .replace("issued=20259 retired=20259 fences=20519 bytes=0",
                             "issued=20246 retired=20246 fences=20504 bytes=0\n"
                             "[NV-GSP] compute batches=6976 grids=97152 waits=90176"))
        path.write_text(wide)
        assert read_run(path, wide=True, selection=True)[3]["primes"].batches == 1
        assert read_run(path)[3]["ice"].batches == 1
        for old, new in (("batches=1 rows=39", "batches=5 rows=39"), ("tmma batches=4", "tmma batches=3"),
                         ("flash batches=4", "flash batches=0"), ("transfers=4", "transfers=3"),
                         ("waits=", "waits=9"), ("fences=", "fences=3"), ("compute batches=", "compute batches=1")):
            assert old in wide
            path.write_text(wide.replace(old, new, 1))
            try:
                read_run(path, wide=True)
            except ValueError:
                continue
            raise AssertionError(f"accepted incorrect 64-row evidence for {old}")
        # Even when all prompts fit either width, the larger arena
        # identifies the driver whose matrix grids span multiple tiles.
        tables = ("[NV-GSP] native tables ready host=924495872 video=10915217408 "
                  "directory=12559450112 instance=12559384576\n")
        if layers == 24:
            joined = (wide.replace("grids=960", "grids=480")
                      .replace("issued=8264 retired=8264 fences=8522", "issued=8285 retired=8285 fences=8543")
                      .replace("batches=4604 grids=63168 waits=58564", "batches=2780 grids=38496 waits=35716"))
        else:
            joined = (wide.replace("grids=1792", "grids=560")
                      .replace("batches=6976 grids=97152 waits=90176", "batches=3304 grids=44848 waits=41544"))
        path.write_text(tables+joined)
        assert read_run(path, selection=True, wide=True)[3]["primes"].batches == 1
        for bad in (joined, tables+wide, tables+joined.replace("projections=", "projections=1", 1),
                    tables+joined.replace("compute batches=", "compute batches=3", 1)):
            path.write_text(bad)
            try:
                read_run(path, wide=True)
            except ValueError:
                continue
            raise AssertionError("mixed physical grids and logical tile counts")
        pack = f"[NV-GSP] tiled weights={240 if layers == 24 else 448}\n"
        tiled = (tables.replace("video=10915217408", "video=9841475584") +
                 joined.replace("count=21 transfers=4\n", "count=22 transfers=4\n" + pack))
        if layers == 24:
            tiled = (tiled.replace("auxiliary=21632", "auxiliary=15488")
                     .replace("batches=2780 grids=38496 waits=35716", "batches=2396 grids=32352 waits=29956"))
        else:
            tiled = (tiled.replace("auxiliary=25216", "auxiliary=18048")
                     .replace("batches=3304 grids=44848 waits=41544", "batches=2792 grids=37680 waits=34888"))
        ring = (f"[NV-GSP] math drained issued=0 retired=0 wraps={63 if layers == 24 else 74} "
                "fadd=00000000 matmul=00000000\n")
        tiled = tiled.replace("[NV-GSP] shutdown", ring + "[NV-GSP] shutdown")
        dual = (tiled.replace("video=9841475584", "video=6016270336")
                .replace("count=22 transfers=4", "count=25 transfers=5")
                .replace("issued=8285 retired=8285 fences=8543", "issued=8286 retired=8286 fences=8544")
                .replace("issued=20246 retired=20246 fences=20504", "issued=20247 retired=20247 fences=20505"))
        for log in (tiled, tiled.replace("video=9841475584", "video=3264806912"), dual):
            path.write_text(log)
            assert read_run(path, selection=True, wide=True)[3]["ice"].batches == 1
        for old, new in ((pack, ""), (pack, pack*2), (ring, ""), ("count=22", "count=21"),
                         ("wraps=", "wraps=9"), ("sequences=4 auxiliary=", "sequences=4 auxiliary=8"),
                         ("compute batches=", "compute batches=2"), ("video=9841475584", "video=10915217408")):
            assert old in tiled
            path.write_text(tiled.replace(old, new, 1))
            try:
                read_run(path, wide=True)
            except ValueError:
                continue
            raise AssertionError(f"accepted incorrect tiled selection evidence for {old}")
        for old, new in (
            ("matched=32", "matched=31"), ("selected=32", "selected=0"),
            ("prefill_ns=123", "prefill_ns=0"), ("first_ns=9", "first_ns=295"),
            ("selection steps=64", "selection steps=63"), ("grids=128", "grids=127"),
            ("readback=1024", "readback=38895616"), ("sequences=4", "sequences=2"),
            ("logits=38895616", "logits=77791232"), ("rows=148", "rows=74"),
            ("uploads=0 bytes=0", "uploads=1 bytes=1"), (fixture, batched),
        ):
            assert old in fixture
            path.write_text(fixture.replace(old, new, 1))
            try:
                read_run(path, selection=True)
            except ValueError:
                continue
            raise AssertionError(f"accepted incorrect selection evidence for {old}")

# The 1.5B service shares one set of packed weights over five sequences.
# Repacking on reconnect, or counting the transposes as decode work, must fail.
chat = """[NV-GSP] native tables ready host=924495872 video=9841475584 directory=12559450112 instance=12559384576
[NV-GSP] inference ready
login:
[STORYD] ready backend=gpu context=8192 layers=28
[STORYD] cached=0 prefix=37 scored=2 batches=1 uploads=540 bytes=928424448 prefill_ns=8 first_ns=10
[CHAT] first reply=OK
[STORYD] cached=39 prefix=24 scored=3 batches=1 uploads=0 bytes=0 prefill_ns=8 first_ns=10
[CHAT] recall reply=mango
[CHAT] reset reply=
[STORYD] cached=0 prefix=43 scored=2 batches=1 uploads=0 bytes=0 prefill_ns=8 first_ns=10
[CHAT] fresh reply=word
[CHAT] reset reply=
[STORYD] cached=0 prefix=37 scored=1 batches=1 uploads=0 bytes=0 prefill_ns=8 first_ns=10
[CHAT] limited reply=OK
[STORYD] cached=38 prefix=25 scored=3 batches=1 uploads=0 bytes=0 prefill_ns=8 first_ns=10
[CHAT] after-limit reply=mango
[STORYD] cached=0 prefix=43 scored=2 batches=1 uploads=0 bytes=0 prefill_ns=8 first_ns=10
[STORYD] cached=0 prefix=37 scored=2 batches=1 uploads=0 bytes=0 prefill_ns=8 first_ns=10
[STORYD] cached=39 prefix=24 scored=3 batches=1 uploads=0 bytes=0 prefill_ns=8 first_ns=10
[CHAT] cli replies=word,OK,mango
[STORY] PASS
[STORYD] stopped
[POWER] reaped storyd pid=27 status=0
[NV-GSP] programs count=22 transfers=4
[NV-GSP] tiled weights=448
[NV-GSP] tmma batches=8 rows=270 grids=1120
[NV-GSP] flash batches=8 rows=270 grids=672
[NV-GSP] prefill batches=8 rows=270 projections=3584 auxiliary=1792 input=1797120
[NV-GSP] selection steps=18 grids=36 readback=288
[NV-GSP] decoder steps=18 sequences=5 auxiliary=2538 input=119808 logits=0 norms=1752180 biases=1146880
[NV-GSP] inference drained completed=13304 q4=11648 fp32=0 q4k=0 q6k=1656 uploads=540 bytes=928424448 hits=13304 releases=1
[NV-GSP] live drained bursts=0 issued=19291 retired=19291 fences=19330 bytes=0
[NV-GSP] compute batches=586 grids=8024 waits=7438
[NV-GSP] math drained issued=0 retired=0 wraps=16 fadd=00000000 matmul=00000000
[NV-GSP] shutdown complete, RISC-V halted
[AEGIS] System halted.
"""
old_chat = (chat.replace("video=9841475584", "video=10915217408").replace("count=22", "count=21")
            .replace("[NV-GSP] tiled weights=448\n", "").replace("auxiliary=2538", "auxiliary=3546")
            .replace("batches=586 grids=8024 waits=7438", "batches=658 grids=9032 waits=8374")
            .replace("wraps=16", "wraps=17"))
dual_chat = (chat.replace("video=9841475584", "video=6016270336")
             .replace("count=22 transfers=4", "count=25 transfers=5")
             .replace("issued=19291 retired=19291 fences=19330", "issued=19292 retired=19292 fences=19331"))
for log in (chat, old_chat, chat.replace("video=9841475584", "video=3264806912"), dual_chat):
    assert verify_chat(log, wide=True) == ([.00001] * 8, "word")
for old, new in (("weights=448", "weights=896"), ("wraps=16", "wraps=15"), ("grids=8024", "grids=8472"),
                 ("count=22", "count=21"), ("auxiliary=2538", "auxiliary=3546"), ("uploads=0", "uploads=540"),
                 ("cached=38", "cached=39"), ("status=0", "status=1"),
                 ("[NV-GSP] decoder", "[NV-GSP] decoder steps=0\n[NV-GSP] decoder")):
    assert old in chat
    try:
        verify_chat(chat.replace(old, new, 1))
    except ValueError:
        continue
    raise AssertionError(f"accepted incorrect chat evidence for {old}")
print("PASS Stories and Qwen grids, batched prefill, selection, chat, decoder steps, transfers, scores and clean release")
