"""Full-prefix NumPy reference for the two pinned Stories K-quant models."""
import numpy as np


def decode(raw, offset, kind, width, rows):
    # Each row consists of complete blocks. Expand the individual bit planes
    # across an entire tensor, independently of the runtime's row decoder.
    block, size = {6: (32, 22), 8: (32, 34), 12: (256, 144), 14: (256, 210)}[kind]
    count = rows * width // block
    b = np.frombuffer(raw, np.uint8, count * size, offset).reshape(count, size)

    def half(at):
        return b[:, at:at+2].copy().view("<f2").astype(np.float32)

    if kind == 8:
        values = b[:, 2:].view(np.int8) * half(0)
    elif kind == 6:
        high = np.unpackbits(b[:, 2:6], axis=1, bitorder="little")
        low = np.concatenate((b[:, 6:] & 15, b[:, 6:] >> 4), axis=1)
        values = ((low | high << 4).astype(np.int16) - 16) * half(0)
    elif kind == 12:
        a, c, t = b[:, 4:8], b[:, 8:12], b[:, 12:16]
        scales = np.concatenate((a & 63, (t & 15) | ((a >> 6) << 4)), axis=1) * half(0)
        mins = np.concatenate((c & 63, (t >> 4) | ((c >> 6) << 4)), axis=1) * half(2)
        q = b[:, 16:].reshape(count, 4, 32)
        quants = np.concatenate((q & 15, q >> 4), axis=2).reshape(count, 8, 32)
        values = scales[:, :, None] * quants - mins[:, :, None]
    else:
        low = b[:, :128].reshape(count, 2, 64)
        high = b[:, 128:192].reshape(count, 2, 32)
        lo = np.concatenate((low & 15, low >> 4), axis=2)
        hi = np.concatenate([(high >> s) & 3 for s in (0, 2, 4, 6)], axis=2)
        q = (lo | hi << 4).astype(np.int16) - 32
        scales = b[:, 192:208].view(np.int8) * half(208)
        values = q.reshape(count, 16, 16) * scales[:, :, None]
    return values.reshape(rows, width).astype(np.float64)


def forward(weights, tokens):
    x = weights["token_embd"][tokens]
    length, dim = x.shape
    heads = dim // 64
    pos = np.arange(length)[:, None, None]
    phase = np.exp(1j * pos / 10000 ** (np.arange(32) / 32))
    mask = np.triu(np.ones((length, length), dtype=bool), 1)

    def norm(x, name):
        return x * weights[name] / np.sqrt(np.mean(x * x, axis=-1, keepdims=True) + 1e-5)

    def rotate(x):
        z = np.ascontiguousarray(x).view(np.complex128).reshape(length, heads, 32)
        return (z * phase).view(np.float64).transpose(1, 0, 2)

    for layer in range(8 if dim == 512 else 12):
        prefix = f"blk.{layer}."
        a = norm(x, prefix + "attn_norm")
        q = rotate(a @ weights[prefix + "attn_q"].T)
        k = rotate(a @ weights[prefix + "attn_k"].T)
        v = (a @ weights[prefix + "attn_v"].T).reshape(length, heads, 64)
        scores = q @ k.transpose(0, 2, 1) / 8
        scores[:, mask] = -np.inf
        probs = np.exp(scores - scores.max(axis=-1, keepdims=True))
        probs /= probs.sum(axis=-1, keepdims=True)
        context = (probs @ v.transpose(1, 0, 2)).transpose(1, 0, 2).reshape(length, dim)
        x = x + context @ weights[prefix + "attn_output"].T
        f = norm(x, prefix + "ffn_norm")
        gate = f @ weights[prefix + "ffn_gate"].T
        hidden = gate * (f @ weights[prefix + "ffn_up"].T) / (1 + np.exp(-gate))
        x = x + hidden @ weights[prefix + "ffn_down"].T
    return weights["output"] @ norm(x[-1], "output_norm")
