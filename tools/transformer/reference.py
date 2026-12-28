#!/usr/bin/env python3
"""Independent Stories and Qwen2.5 reference for testing the native decoder.

Use the pinned tinyllamas/stories15M-q4_0.gguf with --steps 8 --logits FILE.
The private result is a row of 32,000 little-endian floats per generated token.
Rebuild the full prefix on each step to exercise the native KV cache against a
cache-free calculation. Keep the model and generated logits outside git.
"""
import argparse
from array import array
from hashlib import sha256
import math
from pathlib import Path
import struct


MODEL_SHA256 = "66967fbece6dbe97886593fdbb73589584927e29119ec31f08090732d1861739"
K_MODELS = {
    "5f7ce1dbce9408cc06047099130434e9b1a221fc55bbc0e20af8d735ef9cd332",  # 42M
    "b46d48c34b1a184f85fbe2585843557fdd46ec2755c911b0e3c119b58fb39345",  # 110M
}
HEADS, HEAD_SIZE, LAYERS = 6, 48, 6
CONTEXT, VOCAB = 128, 32000


def read_model(path):
    # Decode the pinned subset of GGUF independently of the native reader.
    data = path.read_bytes()
    digest = sha256(data).hexdigest()
    if digest in K_MODELS:
        import k_reference
    elif digest != MODEL_SHA256:
        raise ValueError("expected a pinned Stories15M Q4_0 or Stories42M/110M Q4_K_M model")
    pos = 0

    def unpack(fmt):
        nonlocal pos
        fields = struct.unpack_from("<" + fmt, data, pos)
        pos += struct.calcsize("<" + fmt)
        return fields

    def string():
        nonlocal pos
        length, = unpack("Q")
        pos += length
        return data[pos-length:pos].decode("utf-8")

    _, _, tensor_count, metadata_count = unpack("4sIQQ")
    for _ in range(metadata_count):
        name = string()
        kind, = unpack("I")
        if kind == 9:
            item, count = unpack("IQ")
            if item == 8:
                strings = [string() for _ in range(count)]
                if name == "tokenizer.ggml.tokens":
                    vocab = strings
            else:
                pos += count * 4  # only arrays remaining are F32 scores and I32 types
        elif kind == 8:
            string()
        else:
            pos += 4  # all scalar metadata on this model is 32-bit
    tensors = []
    for _ in range(tensor_count):
        name = string()
        rank, = unpack("I")
        dims = unpack("Q" * rank)
        kind, offset = unpack("IQ")
        tensors.append((name, dims, kind, offset))
    payload = (pos + 31) & ~31
    weights = {}
    for name, dims, kind, offset in tensors:
        start = payload + offset
        if kind == 0:
            tensor = struct.unpack_from(f"<{dims[0]}f", data, start)
        elif digest in K_MODELS:
            tensor = k_reference.decode(data, start, kind, *dims)
        else:
            cols, rows = dims
            tensor = []
            for _ in range(rows):
                v = array("f")
                for _ in range(cols // 32):
                    scale, = struct.unpack_from("<e", data, start)
                    if kind == 2:
                        block = data[start+2:start+18]
                        v.extend(scale * ((x & 15) - 8) for x in block)
                        v.extend(scale * ((x >> 4) - 8) for x in block)
                        start += 18
                    elif kind == 8:
                        v.extend(scale * x for x in struct.unpack_from("<32b", data, start+2))
                        start += 34
                    else:
                        raise ValueError(f"unsupported quantization {kind}")
                tensor.append(v)
        weights[name.removesuffix(".weight")] = tensor
    return vocab, weights


def dot(a, b):
    if hasattr(math, "sumprod"):
        return math.sumprod(a, b)
    if len(a) != len(b):
        raise ValueError("mismatched dot product")
    return math.fsum(x * y for x, y in zip(a, b))


def project(matrix, x):
    return [dot(row, x) for row in matrix]


def norm(x, scale):
    rms = math.sqrt(dot(x, x) / len(x) + 1e-5)
    return [w * v / rms for w, v in zip(scale, x)]


def rotate(x, position):
    # GGUF stores adjacent real and imaginary pairs within each Llama head.
    for i in range(0, len(x), 2):
        angle = position / 10000 ** ((i % HEAD_SIZE) / HEAD_SIZE)
        pair = complex(x[i], x[i+1]) * complex(math.cos(angle), math.sin(angle))
        x[i], x[i+1] = pair.real, pair.imag
    return x


def attention(q, keys, values):
    out = []
    for h in range(HEADS):
        head = slice(h * HEAD_SIZE, (h + 1) * HEAD_SIZE)
        scores = [dot(q[head], k[head]) / math.sqrt(HEAD_SIZE) for k in keys]
        peak = max(scores)
        probs = [math.exp(s - peak) for s in scores]
        total = math.fsum(probs)
        for column in zip(*(v[head] for v in values)):
            out.append(dot(probs, column) / total)
    return out


def forward(weights, tokens):
    if len(weights["output_norm"]) != 288:
        import k_reference
        return k_reference.forward(weights, tokens)
    x = [weights["token_embd"][token] for token in tokens]
    for layer in range(LAYERS):
        w = {key.removeprefix(f"blk.{layer}."): tensor for key, tensor in weights.items()
             if key.startswith(f"blk.{layer}.")}
        a = [norm(row, w["attn_norm"]) for row in x]
        keys = [rotate(project(w["attn_k"], row), i) for i, row in enumerate(a)]
        values = [project(w["attn_v"], row) for row in a]
        for i, row in enumerate(a):
            q = rotate(project(w["attn_q"], row), i)
            context = attention(q, keys[:i+1], values[:i+1])
            mix = project(w["attn_output"], context)
            residual = [u + v for u, v in zip(x[i], mix)]
            ff = norm(residual, w["ffn_norm"])
            gate, up = project(w["ffn_gate"], ff), project(w["ffn_up"], ff)
            hidden = [g * v / (1 + math.exp(-g)) for g, v in zip(gate, up)]
            change = project(w["ffn_down"], hidden)
            x[i] = [u + v for u, v in zip(residual, change)]
    return project(weights["output"], norm(x[-1], weights["output_norm"]))


def is_qwen(path):
    # Select the reader only. Both readers then require a pinned digest.
    with path.open("rb") as model:
        return b"qwen2" in model.read(128)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path)
    prompts = parser.add_mutually_exclusive_group()
    prompts.add_argument("--tokens", help="comma-separated prompt IDs including BOS if needed")
    prompts.add_argument("--fixture", choices=("first", "second"), help="use the matching guest prompt")
    parser.add_argument("--steps", type=int, default=8)
    parser.add_argument("--logits", type=Path, help="write a new binary file with all logits")
    parser.add_argument("--text", type=Path, help="write decoded prompt and greedy output for CLI tests")
    args = parser.parse_args()
    try:
        if is_qwen(args.model):
            import qwen_reference as qwen
            if not args.fixture and not args.tokens:
                raise ValueError("specify --fixture or --tokens for Qwen")
            prefix = (list(qwen.PROMPTS.values())[args.fixture == "second"] if args.fixture else
                      [int(t) for t in args.tokens.split(",")])
            vocab, weights = qwen.read_model(args.model)
            generated, rows = qwen.generate(weights, prefix, args.steps)
            print(f"Qwen2.5 {args.fixture or 'custom'} {len(generated)} tokens {generated}")
            if args.logits:
                with args.logits.open("xb") as out:
                    rows.tofile(out)
            if args.text:
                with args.text.open("xb") as out:
                    out.write(qwen.decode(vocab, generated).encode() + b"\n")
            return
        prompt = args.tokens or ("1,450,2217,7826" if args.fixture == "second" else "1")
        prefix = [int(t) for t in prompt.split(",")]
        if any(t < 0 or t >= VOCAB for t in prefix):
            raise ValueError("invalid prompt token")
        vocab, weights = read_model(args.model)
        context = CONTEXT if len(weights["output_norm"]) == 288 else 1024
        if args.steps < 1 or len(prefix) + args.steps - 1 > context:
            raise ValueError("expected positive steps within the model context")
        result = bytearray()
        for step in range(args.steps):
            logits = forward(weights, prefix)
            token = max(range(VOCAB), key=logits.__getitem__)
            print(f"step={step} token={token} logit={logits[token]:.8f} piece={vocab[token]!r}",
                  flush=True)
            result.extend(struct.pack(f"<{VOCAB}f", *logits))
            prefix.append(token)
        if args.logits:
            with args.logits.open("xb") as out:
                out.write(result)
        if args.text:
            pieces = (bytes([i - 3]) if 3 <= i <= 258 else vocab[i].replace("▁", " ").encode()
                      for i in prefix if i not in (1, 2))
            with args.text.open("xb") as out:
                out.write(b"".join(pieces).removeprefix(b" ") + b"\n")
    except (ValueError, OSError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
