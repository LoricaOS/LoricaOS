#!/usr/bin/env python3
"""Check Qwen's packed rows, rotary grouping and optional pinned chat response."""
import argparse
import math
from pathlib import Path
import struct

import numpy as np

from qwen_reference import EOS, VOCAB, _attention, _expand, _rotate, forward, generate, read_model


def packed_rows():
    # Opposite scale signs in adjacent blocks, with every nibble exercised.
    codes = list(range(-8, 8)) + list(range(7, -9, -1))
    packed = bytes(lo + 8 + 16 * (hi + 8) for lo, hi in zip(codes[:16], codes[16:]))
    data = b"".join(struct.pack("<e", d) + packed for d in (-0.5, 0.25, 1, -2))
    rows = np.frombuffer(data, np.uint8).reshape(2, 2, 18)
    expected = [[d*x for d in pair for x in codes] for pair in ((-0.5, 0.25), (1, -2))]
    np.testing.assert_array_equal(_expand(rows), expected)
    signed = [-128, -1, 0, 127] * 8
    data = struct.pack("<e32b", 0.125, *signed)
    row = np.frombuffer(data, np.uint8).reshape(1, 1, 34)
    np.testing.assert_array_equal(_expand(row), [[x / 8 for x in signed]])


def attention():
    # An independent scalar calculation rotates each key by its position
    # relative to the query. It visits only the already visible positions.
    rng = np.random.default_rng(5070)
    q = rng.normal(size=(5, 14, 64))
    k, v = rng.normal(size=(2, 5, 2, 64))
    phase = np.exp(1j * np.arange(5)[:, None, None] / 1e6 ** (np.arange(32) / 32))
    mask = np.triu(np.ones((5, 5), bool), 1)
    actual = _attention(_rotate(q, phase), _rotate(k, phase), v, mask)
    for t in range(5):
        for h in range(14):
            scores = []
            for pos in range(t + 1):
                terms = []
                for d in range(32):
                    angle = (pos - t) / 1e6 ** (d / 32)
                    a, b = k[pos, h // 7, d::32]
                    terms.append(q[t, h, d] * (a * math.cos(angle) - b * math.sin(angle)))
                    terms.append(q[t, h, d + 32] * (b * math.cos(angle) + a * math.sin(angle)))
                scores.append(math.fsum(terms) / 8)
            weights = [math.exp(s - max(scores)) for s in scores]
            expected = sum(weight * v[pos, h // 7] for pos, weight in enumerate(weights)) / sum(weights)
            np.testing.assert_allclose(actual[t, 64*h:64*(h+1)], expected, rtol=0, atol=1e-13)


def chat(model):
    vocab, weights = read_model(model)
    # user\n2+2=<|im_end|>\n<|im_start|>assistant\n, without a system message.
    prompt = [151644, 872, 198, 17, 10, 17, 28, EOS, 198, 151644, 77091, 198]
    ids, scores = generate(weights, prompt, 4)
    replay = forward(weights, prompt + ids[:-1], last_rows=len(ids))
    np.testing.assert_allclose(replay, scores, rtol=1e-7, atol=1e-7)
    if len(weights["output_norm"]) == 1536:
        assert ids == [17, 10, 17, 28]
        np.testing.assert_array_equal(scores.argmax(axis=1), ids)
        np.testing.assert_allclose(scores[[0, 3]][:, [0, EOS, -1]],
                                   [[4.860942, 1.921619, -4.066180],
                                    [6.934336, -1.848029, -5.857936]], atol=2e-6, rtol=0)
        return
    assert ids == [19, EOS] and [vocab[i] for i in ids] == ["4", "<|im_end|>"]
    assert scores.shape == (2, VOCAB) and scores.dtype == np.dtype("<f4")
    np.testing.assert_array_equal(scores.argmax(axis=1), ids)
    # Keep non-winning scores and the padded vocabulary tail under test too.
    np.testing.assert_allclose(scores[:, [0, EOS, -1]], [[7.598816, -3.795397, -5.547602],
                                                        [2.391639, 19.377533, -3.728247]],
                               atol=2e-6, rtol=0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", nargs="?", type=Path)
    args = parser.parse_args()
    packed_rows()
    attention()
    for invalid in ([], [-1], [VOCAB], [1.5], [[1]]):
        with np.testing.assert_raises(ValueError):
            forward({}, invalid)
    print("PASS packed Q4_0/Q8_0, causal grouped attention, split-half rotation and ID bounds")
    if args.model:
        chat(args.model)
        print("PASS Qwen greedy IDs and vocabulary logits")
