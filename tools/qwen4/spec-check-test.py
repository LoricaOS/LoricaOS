#!/usr/bin/env python3
"""Exercise speculative benchmark accounting without a model, VM, or GPU."""
from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
from pathlib import Path
from runpy import run_path
import unittest
from unittest.mock import Mock, patch

check = run_path(str(Path(__file__).with_name("spec-check.py")))

# Expert promotion stores only. Dense upload also computes one grid.
GPU = """[GPU] routes=710976 expert_hits=527021 expert_uploads=6585 replacements=0 dense_hits=134199 dense_uploads=215 resident_bytes=4333117440 error=0
[GPU-BATCH] expert_calls=88323 expert_max=8 dense_calls=17034 dense_max=8 deferred=9114
[NV-GSP] Qwen4 packed expert=527021 output=134414
[NV-GSP] Qwen4 batches expert=88323 dense=17034 expert_grids=527021 dense_grids=134199
"""

GROUPED = (GPU.replace("expert_max=8", "expert_max=16").replace("dense_max=8", "dense_max=64")
           .replace("_grids=", "_tiles=").replace("packed expert=527021", "packed expert=557021") +
           "[GPU-CHAIN] calls=1500 routes=10000 max=8 pairs=40000\n"
           "[NV-GSP] Qwen4 chains calls=1500 experts=10000 grids=40000\n"
           "[NV-GSP] Qwen4 launches expert=150000 dense=27000\n")

DIAGNOSTIC = GROUPED + ("[GPU-CHECK] Q4_K_2048=350000 max_abs=0 Q4_K_512=187021 max_abs=0 "
                        "Q8_0=134414 max_abs=0\n")

# One startup check per operation, then seeds + advances. Downloads do no math.
STATE = """[ATTN] gdn=0 attn=7400 cpu_gdn=2880 cpu_attn=840 failed_gdn=0 failed_attn=0
[STATE] seeds=840 advances=21000 downloads=240
[NV-GSP] Qwen4 gated_delta=21841 attention=7401
[NV-GSP] Qwen4 state seeds=840 advances=21000 downloads=240
"""


def learned_log(rounds=1, guest=False, diagnostic=False, greedy=False):
    rows = ["[Q4] start", "[Q4] model=qwen4exp layers=40 vocab=248320 bytes=32880804352 load_ns=42"]
    if not greedy:
        rows.append("[LEARN] fit_tokens=324 rows=161 fit_ns=164495")
    for name, (steps, prompt) in check["PROMPTS"].items():
        for w in ((0,) if greedy else (0, 8)):
            learned = w and name == "planets"
            accepted = 5 if learned else 56 if w and name == "weekdays" else 0
            calls = steps - 1 - accepted
            rows.extend([f"[SUITE] case={name} window={w} gpu={int(diagnostic)}",
                         f"[Q4] prompt n={len(prompt.split(','))} ids={prompt}",
                         f"[Q4] cpu threads=4 context=512 batch=64 steps={steps} rounds={rounds}"])
            for i in range(rounds):
                rows.append(f"[STEP] run={i} calls={calls} min_ns=90 median_ns=100 max_ns=110")
                if w:
                    rows.append(f"[SPEC] run={i} window=8 calls={calls} proposed={accepted+int(learned)} "
                                f"accepted={accepted} rollbacks={int(learned)}")
                    rows.append(f"[LEARN] run={i} " + ("proposed=6 accepted=5 rollbacks=1" if learned else
                                                       "proposed=0 accepted=0 rollbacks=0"))
                first = len(rows) + (10000 if guest else 0)
                rows.append(f"[Q4] run={i} first_ns={first} rest_ns={100*calls} ids=" + ",".join(["1"]*steps))
                rows.append(f"[Q4] text={name}")
        if not greedy:
            rows.append(f"[SUITE] case={name} matched={steps}/{steps}")
    if diagnostic:
        rows.append(DIAGNOSTIC)
    rows.append("[Q4] PASS")
    if guest:
        if diagnostic:
            rows.extend(["[NV-GSP] inference drained completed=1", "[NV-GSP] RISC-V halted"])
        rows.extend(check["SHUTDOWN"])
    return "\n".join(rows)


class TestTiming(unittest.TestCase):
    def compare(self, host, guest):
        out = StringIO()
        with patch("sys.argv", ["spec-check.py", "host", "guest"]), \
                patch.object(Path, "read_text", side_effect=[host, guest]), redirect_stdout(out):
            check["main"]()
        self.assertIn("PASS suite", out.getvalue())
        self.assertEqual(out.getvalue().count("same tokens"), 6)
        return out.getvalue()

    def test_matching_rounds(self):
        result = self.compare(learned_log(3), learned_log(3, guest=True))
        self.assertEqual(result.count("guest / host 100.00%"), 6)
        self.assertIn("median of 2 warm rounds", result)

    def test_different_rounds_preserve_parity_checks(self):
        for a, b in [(1, 3), (2, 4)]:
            result = self.compare(learned_log(a), learned_log(b, guest=True))
            self.assertNotIn("guest / host", result)
            self.assertIn("round counts differ", result)
        bad = learned_log(3, guest=True).replace(" ids=1,1,", " ids=2,1,")
        with self.assertRaises(SystemExit), redirect_stderr(StringIO()):
            self.compare(learned_log(1), bad)

    def test_stage_timings(self):
        prefix = ("[Q4-TIME] run=0 lookup=1 inject=0 draft=0 handoff=1 target=80 "
                  "sync=5 select=7 rollback=0 other=6\n")
        raw = ("[STEP] run=0 calls=1 min_ns=100 median_ns=100 max_ns=100\n"
               "[Q4] run=0 first_ns=50 rest_ns=100 ids=1,2\n[Q4] text=test\n")
        check["summary"](prefix + raw, 0, 2, 1, set())
        for invalid in (prefix + prefix, prefix.replace("target=80", "target=79"),
                        prefix.replace("run=0", "run=1"), prefix.replace("lookup=1 inject=0", "lookup=0 inject=1"),
                        prefix.replace("draft=0", "draft=-1")):
            with self.assertRaises(ValueError):
                check["summary"](invalid + raw, 0, 2, 1, set())

    def test_replay_is_diagnostic_only(self):
        capture = learned_log(2, guest=True, diagnostic=True)
        result = self.compare(learned_log(2), capture)
        self.assertNotIn("guest / host", result)
        self.assertIn("diagnostic only", result)
        source = Mock()
        source.read_text.return_value = capture
        with redirect_stdout(StringIO()) as out:
            records, profile, ok = check["report"](source, set(), True)
        self.assertTrue(ok and len(records) == 6 and profile[0] == 4)
        self.assertIn("CPU replay", out.getvalue())
        self.assertIn("checked projection outputs", out.getvalue())
        for label in ("TTFT", "tok/s", "gain"):
            self.assertNotIn(label, out.getvalue())


class TestCounters(unittest.TestCase):
    def check_mutations(self, validate, original, changes):
        with redirect_stdout(StringIO()):
            validate(original)
            for before, after in changes:
                with self.subTest(before=before):
                    self.assertIn(before, original)
                    with self.assertRaises(ValueError):
                        validate(original.replace(before, after, 1))

    def test_cold_experts(self):
        row = "[Q4-EXPERT] cold=51318 vnni=1 spare_uploads=51\n"
        self.check_mutations(lambda s: check["projections"](s, True), GROUPED + row, [
            ("cold=51318", "cold=51319"), ("cold=51318", "cold=-1"),
            ("vnni=1", "vnni=2"), ("vnni=1", ""),
            ("spare_uploads=51", "spare_uploads=-1"),
            ("spare_uploads=51", "spare_uploads=6586"), (row, row + row)])

    def test_batched_projections(self):
        self.check_mutations(lambda s: check["projections"](s, True), GPU, [
            ("packed expert=527021", "packed expert=533606"), ("output=134414", "output=134199"),
            ("expert_grids=527021", "expert_grids=527020"), ("dense_grids=134199", "dense_grids=134198"),
            ("expert_calls=88323", "expert_calls=88324"), ("dense_calls=17034", "dense_calls=17035"),
            ("routes=710976", "routes=527020"), ("resident_bytes=4333117440", "resident_bytes=4333117441"),
            ("replacements=0", "replacements=1"), ("expert_uploads=6585", "expert_uploads=6586"),
            ("expert_max=8", "expert_max=9"), ("dense_max=8", "dense_max=9"), ("error=0", "error=5")])

    def test_recurrent_accounting(self):
        self.check_mutations(lambda s: check["attention"](s, True), STATE, [
            ("gated_delta=21841", "gated_delta=21840"), ("attention=7401", "attention=7400"),
            ("seeds=840", "seeds=839"), ("advances=21000", "advances=21001"),
            ("downloads=240", "downloads=241"), ("failed_gdn=0", "failed_gdn=1")])
        # Even when kernel and user counters agree, no state can be
        # advanced before its seed or downloaded twice.
        for bad in (STATE.replace("downloads=240", "downloads=841"),
                    STATE.replace("seeds=840 advances=21000 downloads=240",
                                  "seeds=0 advances=21840 downloads=0")):
            with redirect_stdout(StringIO()), self.assertRaises(ValueError):
                check["attention"](bad, True)

    def test_required_windows(self):
        rows = ["[Q8-DRAFT] hits=14 uploads=1 heads=10 layers=5", "[Q8-WIDE] windows=10",
                "[Q8-VERIFY] windows=8", "[Q8-WINDOW] calls=16",
                "[ATTN-WINDOW] gdn=3 tokens=18 replay=5 attn=2 queries=12"]
        self.check_mutations(check["check_windows"], "\n".join(rows), [
            *((row, "") for row in rows), ("attn=2", "attn=0"), ("replay=5", "replay=0"),
            ("layers=5", "layers=0"), ("calls=16", "calls=0"), ("heads=10", "heads=0"),
            ("windows=10", "windows=0"), ("calls=16", "calls=16 calls=16")])

    def test_attention_windows(self):
        row = "[ATTN-WINDOW] gdn=300 tokens=1200 replay=270 attn=90 queries=390\n"
        self.check_mutations(lambda s: check["attention"](s, True), STATE + row, [
            ("gdn=300", "gdn=0"), ("tokens=1200", "tokens=2701"), ("replay=270", "replay=2701"),
            ("attn=90", "attn=0"), ("queries=390", "queries=179"), ("queries=390", "queries=811")])
        empty = STATE + "[ATTN-WINDOW] gdn=0 tokens=0 replay=0 attn=0 queries=0\n"
        self.check_mutations(lambda s: check["attention"](s, True, 0), empty, [("queries=0", "queries=1")])
        with redirect_stdout(StringIO()), self.assertRaises(ValueError):
            check["attention"](empty, True)

    def test_grouped_projection_accounting(self):
        self.check_mutations(lambda s: check["projections"](s, True), GROUPED, [
            ("packed expert=557021", "packed expert=527021"), ("expert_max=16", "expert_max=17"),
            ("dense_max=64", "dense_max=65"), ("max=8 pairs=", "max=9 pairs="),
            ("grids=40000", "grids=30000"), ("calls=1500", "calls=1200"),
            ("launches expert=150000", "launches expert=527022"), ("dense=27000", "dense=0"),
            ("expert_tiles=527021", "expert_tiles=557021"), ("pairs=40000", "pairs=90000")])

    def test_routed_wide_projections(self):
        log = GROUPED.replace("grids=40000", "grids=4500") + "[Q8-PROJ] hits=3600 uploads=150\n"
        self.check_mutations(lambda s: check["projections"](s, True), log, [
            ("grids=4500", "grids=4501"), ("grids=4500", "grids=40000"),
            ("hits=3600", "hits=134199"), ("uploads=150", "uploads=215"),
            ("uploads=150", "uploads=0")])

    def test_draft_and_wide_accounting(self):
        log = GROUPED.replace("grids=40000", "grids=4500")
        log += ("[Q8-PROJ] hits=3600 uploads=150\n"
                "[Q8-WIDE] windows=20 columns=120 tiles=480\n"
                "[Q8-VERIFY] windows=21 columns=107 tiles=753\n"
                "[Q8-DRAFT] hits=925 uploads=55 heads=400 layers=580\n")
        self.check_mutations(lambda s: check["projections"](s, True), log, [
            ("uploads=55", "uploads=65"), ("layers=580", "layers=581"),
            ("heads=400", "heads=-1"), ("hits=925", "hits=-1"),
            ("columns=120", "columns=39"), ("tiles=480", "tiles=1441"),
            ("windows=20", "windows=0"), ("columns=120", "columns=181"),
            ("uploads=150", "uploads=160")])
        with redirect_stdout(StringIO()), self.assertRaises(ValueError):
            check["projections"](log, True, 0)

    def test_q8_windows(self):
        log = GROUPED.replace("grids=40000", "grids=4500") + "[Q8-PROJ] hits=3600 uploads=150\n"
        row = "[Q8-WINDOW] calls=120 columns=870 tiles=5100 max_columns=9\n"
        kernel = "[NV-GSP] Qwen4 Q8 windows calls=120 columns=870 tiles=5100 max=9\n"
        self.check_mutations(lambda s: check["projections"](s, True), log + row + kernel, [
            ("calls=120", "calls=121"), ("columns=870", "columns=871"), ("tiles=5100", "tiles=5101"),
            ("max_columns=9", "max_columns=8"), (kernel, ""), (row, ""), (kernel, kernel*2)])
        # Agreement between kernel and userspace cannot excuse impossible counts.
        self.check_mutations(lambda s: check["projections"](s, False), log + row, [
            ("columns=870", "columns=246"), ("columns=870", "columns=1081"), ("tiles=5100", "tiles=7681"),
            ("max_columns=9", "max_columns=10"), ("tiles=5100", "tiles=869")])

    def test_multi_token_projections(self):
        log = GROUPED.replace("grids=40000","grids=4500").replace("max=8 pairs=", "max=65 pairs=")
        log += ("[Q8-PROJ] hits=3600 uploads=150\n"
                "[Q8-VERIFY] windows=21 columns=107 tiles=753\n"
                "[GPU-MULTI] calls=100 routes=5000 tokens=810 max_tokens=9 max_routes=65\n"
                "[NV-GSP] Qwen4 verification calls=100 experts=5000 tokens=810 max=65\n")
        self.check_mutations(lambda s: check["projections"](s, True), log, [
            ("calls=100 routes=5000", "calls=101 routes=5000"), ("experts=5000", "experts=4999"),
            ("tokens=810","tokens=910"), ("tokens=810","tokens=620"),
            ("max_tokens=9","max_tokens=8"), ("max=65 pairs=", "max=66 pairs="),
            ("columns=107","columns=190"), ("tiles=753","tiles=0"),
            ("tiles=753","tiles=30000"), ("max_routes=65","max_routes=64"),
            ("verification calls=", "missing calls="), ("[GPU-MULTI]", "[missing]")])

    def test_greedy_only_gpu(self):
        def validate(log):
            source = Mock()
            source.read_text.return_value = log
            records, _, ok = check["report"](source, set(), True)
            self.assertTrue(ok)
            self.assertEqual(set(records), {(name, 0) for name in check["PROMPTS"]})

        multi = "[GPU-MULTI] calls=0 routes=0 tokens=0 max_tokens=0 max_routes=0"
        counters = (GROUPED.replace("grids=40000", "grids=4500") +
                    "[Q8-PROJ] hits=3600 uploads=150\n"
                    "[Q8-VERIFY] windows=0 columns=0 tiles=0\n" + multi + "\n")
        log = learned_log(guest=True, diagnostic=True, greedy=True).replace(DIAGNOSTIC, counters)
        self.check_mutations(validate, log, [
            (multi, multi + "\n[NV-GSP] Qwen4 verification calls=0 experts=0 tokens=0 max=0"),
            ("max=8 pairs=", "max=9 pairs="), ("windows=0 columns=0 tiles=0", "windows=1 columns=2 tiles=2"),
            *[(multi, multi.replace(key+"=0", key+"=1")) for key in
              ("calls", "routes", "tokens", "max_tokens", "max_routes")]])
        # The same empty counters are a failure when verification was requested.
        paired = learned_log(guest=True, diagnostic=True).replace(DIAGNOSTIC, counters)
        source = Mock()
        source.read_text.return_value = paired
        with redirect_stdout(StringIO()), self.assertRaises(ValueError):
            check["report"](source, set(), True)

    def test_numerical_checks(self):
        self.check_mutations(lambda s: check["projections"](s, True), DIAGNOSTIC, [
            ("max_abs=0", "max_abs=1e-8"), ("max_abs=0", "max_abs=nan"),
            ("512=187021", "512=187020"), ("Q8_0=134414", "Q8_0=134199"),
            ("2048=350000", "2048=350001"), ("Q4_K_2048", "missing")])

    def test_learned_hits_separate_from_lookup(self):
        def validate(log):
            source = Mock()
            source.read_text.return_value = log
            self.assertTrue(check["report"](source, set())[2])

        row = "[LEARN] run=0 proposed=6 accepted=5 rollbacks=1"
        self.check_mutations(validate, learned_log(), [
            (row, ""), (row, "[LEARN] run=0 proposed=0 accepted=0 rollbacks=0"),
            (row, "[LEARN] run=0 proposed=6 accepted=6 rollbacks=0"), ("fit_tokens=324", "fit_tokens=0")])

    def test_shared_rounding_drift(self):
        key = ("planets", 8)
        check["check_pinned"]({key: ((check["LONG_IDS"], ""), 0)})
        tokens = check["LONG_IDS"].split(",")
        self.assertEqual(tokens[46], "10724")
        tokens[46] = "7995"
        with self.assertRaisesRegex(ValueError, "differs from pinned"):
            check["check_pinned"]({key: ((",".join(tokens), ""), 0)})

    def test_dflash_profile(self):
        def validate(log):
            source = Mock()
            source.read_text.return_value = log
            self.assertTrue(check["report"](source, set())[2])

        text = learned_log().replace("[LEARN]", "[DFLASH]").replace(
            "fit_tokens=324 rows=161 fit_ns=164495", "block=8 top_k=16 layers=5 mask=248077 load_ns=2048")
        self.check_mutations(validate, text, [
            ("block=8", "block=0"), ("mask=248077", "mask=0"), ("layers=5", "layers=4"),
            ("load_ns=2048", "load_ns=0"), ("top_k=16", "top_k=32"),
            ("[DFLASH] run=", "[LEARN] run="), ("[DFLASH] run=", "[missing] run=")])

    def test_cpu_verification_dispatch(self):
        def validate(log):
            source = Mock()
            source.read_text.return_value = log
            self.assertTrue(check["report"](source, set())[2])

        row = "[Q8-CPU] vnni=1 groups=160"
        log = learned_log() + "\n" + row
        self.check_mutations(validate, log, [
            (row, row + "\n" + row), ("vnni=1", "vnni=2"), ("vnni=1", "vnni=0"),
            ("groups=160", "groups=0"), ("groups=160", "groups=-1"), ("groups=160", "")])
        with redirect_stdout(StringIO()):
            validate(log.replace(row, "[Q8-CPU] vnni=0 groups=0"))

    def test_neural_profile_and_counts(self):
        def profile(log):
            source = Mock()
            source.read_text.return_value = log
            _, config, passed = check["report"](source, set())
            self.assertTrue(passed)
            return config

        net = learned_log().replace("[LEARN]", "[NEURAL]").replace("fit_ns=", "hidden=24 epochs=20 fit_ns=")
        self.check_mutations(profile, net, [
            ("epochs=20", "epochs=0"), ("hidden=24", "hidden=0"),
            ("[NEURAL] run=0", "[LEARN] run=0"),
            ("[NEURAL] run=0 proposed=6 accepted=5 rollbacks=1",
             "[NEURAL] run=0 proposed=0 accepted=0 rollbacks=0")])
        pointer = "[POINTER] examples=100 positive=40 hidden=16 span=4\n"
        pointer += net.replace("[NEURAL] run=0", "[POINTER] run=0 proposed=0 accepted=0 rollbacks=0\n[NEURAL] run=0")
        pointer = pointer.replace("[POINTER] run=0 proposed=0 accepted=0 rollbacks=0\n[NEURAL] run=0 proposed=6",
                                  "[POINTER] run=0 proposed=3 accepted=2 rollbacks=1\n[NEURAL] run=0 proposed=6")
        self.check_mutations(profile, pointer, [
            ("positive=40", "positive=100"), ("span=4","span=2"), ("[POINTER] run=", "[missing] run="),
            ("proposed=3 accepted=2", "proposed=7 accepted=6"), ("proposed=3 accepted=2", "proposed=4 accepted=2"),
            ("proposed=3 accepted=2 rollbacks=1", "proposed=3 accepted=2 rollbacks=0")])
        with redirect_stdout(StringIO()):
            self.assertNotEqual(profile(pointer), profile(net))
            self.assertNotEqual(profile(net), profile(learned_log()))
            self.assertNotEqual(profile(net), profile(net.replace("[NEURAL] run=0 proposed=6 accepted=5",
                                                                   "[NEURAL] run=0 proposed=5 accepted=4")))


if __name__ == "__main__":
    unittest.main()
