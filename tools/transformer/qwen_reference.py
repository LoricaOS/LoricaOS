#!/usr/bin/env python3
"""Full-prefix NumPy reference for the pinned Qwen2.5 Instruct Q4_0 GGUFs.

Supply the exact prompt IDs including any chat delimiters. There is no
automatic BOS. The optional output holds one little-endian FP32 vocabulary
row per prediction, including the EOS prediction if reached.
"""
import argparse
from hashlib import sha256
from pathlib import Path
import struct

import numpy as np


MODEL_SHA256 = "7671c0c304e6ce5a7fc577bcb12aba01e2c155cc2efd29b2213c95b18edaf6ed"
VOCAB, EOS = 151936, 151645
LARGE_SHA256 = "dcd819ff094852c38faba6873d8ff0c9d51eadb2844539e52042ae5d647bbfdb"
# Number of layers and query heads, keyed by embedding width.
SHAPES = {896: (24, 14), 1536: (28, 12)}
CONTEXT = 32768
ROPE_BASE = 1000000.0
EPS = float(np.float32(1e-6))


# From the official Qwen tokenizer with its default single-turn system message.
_START = [151644, 8948, 198, 2610, 525, 1207, 16948, 11, 3465, 553, 54364,
          14817, 13, 1446, 525, 264, 10950, 17847, 13, 151645, 198, 151644, 872, 198]
_REPLY = [151645, 198, 151644, 77091, 198]
PROMPTS = {
    "primes": _START + [852, 279, 1156, 4236, 10250, 5109, 13] + _REPLY,
    "ice": _START + [641, 825, 11652, 11, 3170, 1558, 9853, 2224, 389, 3015, 30] + _REPLY,
}


def decode(vocab, ids):
    # Map the reversible GPT-2 alphabet back to UTF-8 bytes.
    plain = set(range(33, 127)) | set(range(161, 173)) | set(range(174, 256))
    escaped = [byte for byte in range(256) if byte not in plain]
    table = {chr(i): i for i in plain}
    table.update({chr(i + 256): byte for i, byte in enumerate(escaped)})
    return bytes(table[c] for i in ids if i != EOS for c in vocab[i]).decode()


def _expand(blocks, dtype=np.float64):
    """Decode Q4_0 or Q8_0 blocks using their signed FP16 scales."""
    scales = blocks[..., :2].view("<f2")
    packed = blocks[..., 2:]
    if packed.shape[-1] == 16:
        # Each byte supplies positions i and i+16 within a block.
        values = np.concatenate((packed & 15, packed >> 4), axis=-1).astype(np.int8) - 8
    else:
        values = packed.view(np.int8)
    return np.multiply(values, scales, dtype=dtype).reshape(len(blocks), -1)


def read_model(path):
    """Return raw GGUF vocabulary strings and weights for forward/generate."""
    data = Path(path).read_bytes()
    if sha256(data).hexdigest() not in (MODEL_SHA256, LARGE_SHA256):
        raise ValueError("expected the pinned Qwen2.5 Instruct Q4_0 GGUFs")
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
        return data[pos-length:pos].decode()

    _, _, ntensors, nfields = unpack("4sIQQ")
    # The pinned GGUF has only strings, uint32, float32, bool, arrays of
    # strings and an int32 token-type array. No tokenizer is used here.
    for _ in range(nfields):
        key = string()
        kind, = unpack("I")
        if kind == 8:
            string()
        elif kind == 9:
            item, count = unpack("IQ")
            if item == 8:
                if key == "tokenizer.ggml.tokens":
                    vocab = [string() for _ in range(count)]
                else:
                    for _ in range(count):
                        length, = unpack("Q")
                        pos += length
            else:
                pos += count * 4
        else:
            pos += 1 if kind == 7 else 4

    tensors = []
    for _ in range(ntensors):
        name = string().removesuffix(".weight")  # preserve the distinct .bias names
        rank, = unpack("I")
        dims = unpack("Q" * rank)
        kind, offset = unpack("IQ")
        tensors.append((name, dims, kind, offset))
    base = (pos + 31) & ~31
    weights = {}
    for name, dims, kind, offset in tensors:
        start = base + offset
        if kind == 0:
            tensor = np.frombuffer(data, "<f4", dims[0], start).astype(np.float64)
        elif kind == 14:
            # Expand the 1.5B Q6_K vocabulary head in bounded row groups.
            from k_reference import decode as decode_k
            width, rows = dims
            tensor = np.empty((rows, width), np.float32)
            for i in range(0, rows, 2048):
                n = min(2048, rows - i)
                tensor[i:i+n] = decode_k(data, start + i*width//256*210, kind, width, n)
        else:
            width, rows = dims
            stride = {2: 18, 8: 34}[kind]
            blocks = np.ndarray((rows, width // 32, stride), np.uint8, data, start)
            # Integer multiples of FP16 scales fit exactly in FP32 storage.
            # Inputs and accumulation remain FP64, even for the larger model.
            tensor = blocks.copy() if name == "token_embd" else _expand(blocks, np.float32)
        weights[name] = tensor
    return vocab, weights


def _rotate(x, phase):
    # Qwen's real and imaginary components occupy separate head halves.
    real, imag = np.split(x, 2, axis=-1)
    z = (real + 1j * imag) * phase
    return np.concatenate((z.real, z.imag), axis=-1)


def _attention(q, k, v, mask):
    length, heads, width = q.shape
    kv = k.shape[1]
    grouped = q.transpose(1, 0, 2).reshape(kv, heads // kv, length, width)
    scores = grouped @ k.transpose(1, 2, 0)[:, None] / np.sqrt(width)
    scores[..., mask] = -np.inf
    probs = np.exp(scores - scores.max(axis=-1, keepdims=True))
    probs /= probs.sum(axis=-1, keepdims=True)
    mixed = probs @ v.transpose(1, 0, 2)[:, None]
    return mixed.reshape(heads, length, width).transpose(1, 0, 2).reshape(length, heads*width)


def forward(weights, tokens, *, last_rows=None):
    """Compute FP64 predictions at the last position or the last N positions.

    A causal mask excludes future tokens even when verifying many positions
    together. Each row predicts the token immediately after that position.
    """
    tokens = np.asarray(tokens)
    if (tokens.ndim != 1 or not 0 < tokens.size <= CONTEXT or tokens.dtype.kind not in "iu"
            or tokens.min() < 0 or tokens.max() >= VOCAB):
        raise ValueError("expected a nonempty sequence of valid prompt IDs within context")
    x = _expand(weights["token_embd"][tokens])
    length, dim = x.shape
    layers, heads = SHAPES[dim]
    head_size = dim // heads
    mask = np.triu(np.ones((length, length), dtype=bool), 1)
    freq = ROPE_BASE ** (-np.arange(0, head_size, 2) / head_size)
    phase = np.exp(1j * np.arange(length)[:, None, None] * freq)

    def norm(x, key):
        return x * weights[key] / np.sqrt(np.mean(x * x, axis=-1, keepdims=True) + EPS)

    for layer in range(layers):
        prefix = f"blk.{layer}."
        a = norm(x, prefix + "attn_norm")

        def project(name):
            key = prefix + "attn_" + name
            return (a @ weights[key].T + weights[key + ".bias"]).reshape(length, -1, head_size)

        q = _rotate(project("q"), phase)
        k = _rotate(project("k"), phase)
        context = _attention(q, k, project("v"), mask)
        x += context @ weights[prefix + "attn_output"].T
        f = norm(x, prefix + "ffn_norm")
        gate = f @ weights[prefix + "ffn_gate"].T
        hidden = gate * np.exp(-np.logaddexp(0, -gate)) * (f @ weights[prefix + "ffn_up"].T)
        x += hidden @ weights[prefix + "ffn_down"].T

    if last_rows is None:
        scores = weights["output"] @ norm(x[-1], "output_norm")
    else:
        if not 1 <= last_rows <= length:
            raise ValueError("invalid reference suffix length")
        scores = norm(x[-last_rows:], "output_norm") @ weights["output"].T
    if not np.isfinite(scores).all():
        raise ValueError("non-finite reference logits")
    return scores


def generate(weights, tokens, steps, stop_eos=True):
    """Return greedy IDs and a [generated, VOCAB] little-endian FP32 array."""
    prefix = list(tokens)
    if steps < 1 or len(prefix) + steps - 1 > CONTEXT:
        raise ValueError("expected positive steps within context")
    generated, rows = [], []
    for _ in range(steps):
        scores = forward(weights, prefix)
        token = int(np.argmax(scores))
        rows.append(scores.astype("<f4"))
        generated.append(token)
        if stop_eos and token == EOS:
            break
        prefix.append(token)
    return generated, np.stack(rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path)
    parser.add_argument("--tokens", required=True, help="comma-separated prompt IDs")
    parser.add_argument("--steps", type=int, default=8)
    parser.add_argument("--logits", type=Path, help="write a new file with all predictions")
    args = parser.parse_args()
    try:
        tokens = [int(t) for t in args.tokens.split(",")]
        vocab, weights = read_model(args.model)
        ids, scores = generate(weights, tokens, args.steps)
        for step, token in enumerate(ids):
            print(f"step={step} token={token} logit={scores[step, token]:.8f} piece={vocab[token]!r}")
        if args.logits:
            with args.logits.open("xb") as out:
                scores.tofile(out)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
