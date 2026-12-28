#!/usr/bin/env python3
"""Compare native guest output to two independent, uncached full-prefix runs."""
import argparse
from pathlib import Path
import re

from reference import VOCAB, forward, is_qwen, read_model
from storylog import read_run


def continuation(vocab, weights, prefix):
    tokens = list(prefix)
    generated = []
    for _ in range(32):
        scores = forward(weights, tokens)
        winner = max(range(VOCAB), key=scores.__getitem__)
        generated.append(winner)
        tokens.append(winner)
    # The console renders control characters, including byte token 13, as spaces.
    pieces = (chr(i - 3) if 3 <= i <= 258 else vocab[i] for i in tokens[1:])
    text = "".join(pieces).replace("▁", " ").removeprefix(" ")
    text = re.sub(r"[\x00-\x1f\x7f]", " ", text)
    return generated, text


def verify(path, expected, backend, dim, gpu, resident=False, decoder=False, batched=False, selection=False, wide=False):
    layers, cpu, cached, samples = read_run(path, gpu, resident, decoder, batched, selection, wide)
    if layers != {288: 6, 512: 8, 768: 12, 896: 24, 1536: 28}[dim] or (backend and cpu != backend):
        raise ValueError(f"{path}: unexpected configuration {layers} layers, {cpu}")
    winners = 32 if layers >= 24 else 8
    for name, (tokens, text) in expected.items():
        if samples[name].text != text:
            raise ValueError(f"{path}: incorrect 32-token continuation for {name}")
        if samples[name].ids != ",".join(map(str, tokens[:winners])):
            raise ValueError(f"{path}: incorrect winners for {name}")
    mode = " GPU decoder" if decoder else " resident GPU" if cached else " GPU" if gpu else ""
    if any(s.batches for s in samples.values()):
        mode = " flash GPU decoder" if wide else " batched GPU decoder"
    if all(s.selected_ns for s in samples.values()):
        mode += " + 64 GPU selections"
    scores = 16 * (151936 if layers >= 24 else VOCAB)
    print(f"{path.name} PASS {cpu}{mode}, both 32-token texts, {winners * 2} winners, {scores} scores and halt")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path)
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--expect", choices=("scalar", "avx2", "avx512"))
    parser.add_argument("--gpu", action="store_true", help="require matching GPU completions and teardown")
    parser.add_argument("--resident", action="store_true",
                        help="require GPU residency, one upload per tile, reuse and release")
    parser.add_argument("--decoder", action="store_true",
                        help="require on-device layers, KV cache and token-level transfers")
    parser.add_argument("--batched", action="store_true",
                        help="require both Qwen prompts to use batched GPU prefill (implies --decoder)")
    parser.add_argument("--selection", action="store_true",
                        help="require every greedy token to be replayed using GPU selection")
    parser.add_argument("--wide", action="store_true",
                        help="require 64- or 512-row Tensor Core and flash prefill (implies --batched)")
    args = parser.parse_args()
    if is_qwen(args.model):
        import qwen_reference as qwen
        vocab, weights = qwen.read_model(args.model)
        expected = {}
        try:
            samples = read_run(args.logs[0], args.gpu, args.resident, args.decoder,
                               args.batched, args.selection, args.wide)[3]
        except (OSError, ValueError) as exc:
            parser.error(str(exc))
        for name, prompt in qwen.PROMPTS.items():
            # Teacher forcing: predict all 32 tokens in one independent
            # causal pass. A wrong ID fails at its own position, before
            # it can affect the expected winner at a later position.
            if name not in samples:
                parser.error("expected Qwen benchmark samples")
            observed = list(map(int, samples[name].ids.split(",")))
            scores = qwen.forward(weights, prompt + observed[:-1], last_rows=32)
            tokens = scores.argmax(axis=1).tolist()
            if observed != tokens:
                parser.error(f"incorrect {name} continuation in {args.logs[0]}")
            end = next((i for i, t in enumerate(tokens) if t in (qwen.EOS, 151643)), len(tokens))
            text = re.sub(r"[\x00-\x1f\x7f]", " ", qwen.decode(vocab, tokens[:end]))
            expected[name] = tokens, text
    else:
        vocab, weights = read_model(args.model)
        expected = {
            "bos": continuation(vocab, weights, [1]),
            "girl": continuation(vocab, weights, [1, 450, 2217, 7826]),
        }
    for path in args.logs:
        try:
            verify(path, expected, args.expect, len(weights["output_norm"]), args.gpu, args.resident,
                   args.decoder, args.batched, args.selection, args.wide)
        except (OSError, ValueError) as exc:
            parser.error(str(exc))


if __name__ == "__main__":
    main()
