#!/usr/bin/env python3
"""Repackage a Qwen4-35B-A3B Basalt v2 DFlash2 section for our pinned llama.cpp.

The Q8_0 matrices and BF16 codebooks already have the GGML byte layout.
Keep them intact. The target supplies the tokenizer, embeddings and output
head. No checkpoint download, custom Python modules or model inference.
"""
import argparse
import json
import math
import mmap
import os
from pathlib import Path
import struct
from tempfile import NamedTemporaryFile

UINT, INT, FLOAT, BOOL, STRING, ARRAY = 4, 5, 6, 7, 8, 9
F32, Q8_0, I64, BF16 = 0, 8, 27, 30
SIZES = (1, 1, 2, 2, 4, 4, 4, 1, 0, 0, 8, 8, 8)
HIDDEN, VOCAB = 2048, 248320


def require(ok, message):
    if not ok:
        raise ValueError(message)


def string(s):
    raw = s.encode()
    return struct.pack("<Q", len(raw)) + raw


def section(pack):
    magic, version, n, size = struct.unpack("<8sIIQ", pack.read(24))
    require(magic == b"BASALTMF" and version == 2 and n <= 511 and
            size == os.fstat(pack.fileno()).st_size, "expected one Basalt v2 pack")
    found = {}
    pack.seek(64)
    for _ in range(n):
        name, offset, length = struct.unpack("<64sQQ48x", pack.read(128))
        name = name.rstrip(b"\0")
        require(name not in found and 65536 <= offset < offset + length <= size, "invalid section")
        found[name] = offset, length
    offset, length = found[b"meta"]
    pack.seek(offset)
    d = json.loads(pack.read(length))["dflash2"]
    offset, length = found[b"dflash2"]
    require(d["section"] == "dflash2" and d["format"] == "tensors" and d["bytes"] == length,
            "draft tensor section mismatch")
    return found, d


def target_header(src):
    """Copy the encoded tokenizer entries exactly, including non-UTF8 tokens."""
    magic, version, tensors, count = struct.unpack_from("<4sIQQ", src)
    alignment = 32
    arch = None
    require(magic == b"GGUF" and version == 3, "expected GGUF v3 target")
    pos = 24
    fields = {}
    for _ in range(count):
        length, = struct.unpack_from("<Q", src, pos)
        start = pos + 8 + length
        key = src[pos+8:start].decode()
        kind, = struct.unpack_from("<I", src, start)
        pos = start + 4
        n = 1
        if kind == ARRAY:
            kind, n = struct.unpack_from("<IQ", src, pos)
            pos += 12
        if kind == STRING:
            for _ in range(n):
                pos += 8 + struct.unpack_from("<Q", src, pos)[0]
        else:
            require(kind < len(SIZES) and SIZES[kind], "unsupported GGUF field")
            pos += n*SIZES[kind]
        require(pos <= len(src) and key not in fields, "invalid metadata")
        if key.startswith("tokenizer."):
            fields[key] = src[start:pos]
        if key == "general.architecture":
            arch = src[start+4:pos]
        if key == "general.alignment":
            alignment, = struct.unpack_from("<I", src, start + 4)
    require(arch == string("qwen4exp"), "expected qwen4exp target")
    require(fields["tokenizer.ggml.tokens"][:16] == struct.pack("<IIQ", ARRAY, STRING, VOCAB),
            "Qwen4 tokenizer size mismatch")
    return fields, (pos, tensors, alignment)


def tier(pack, sections, src, directory):
    """Keep the first sorted vocabulary tier. DFlash uses absolute token IDs
    to scatter these head logits before scoring with the full codebooks."""
    off, length = sections[b"mtp/draft_vocab"]
    require(length % 4 == 0 and 0 < length <= 4*VOCAB, "invalid draft vocabulary")
    pack.seek(off)
    ids = struct.unpack(f"<{length//4}i", pack.read(length))
    split = next((i for i in range(1, len(ids)) if ids[i] < ids[i-1]), len(ids))
    ids = ids[:split]
    require(len(ids) >= 16 and len(set(ids)) == len(ids) and 0 <= ids[0] <= ids[-1] < VOCAB,
            "invalid first vocabulary tier")
    pos, count, alignment = directory
    require(0 < alignment <= 4096 and not alignment & (alignment-1), "invalid GGUF alignment")
    head = None
    for _ in range(count):
        n, = struct.unpack_from("<Q", src, pos)
        name = src[pos+8:pos+8+n]
        dim, = struct.unpack_from("<I", src, pos+8+n)
        require(1 <= dim <= 4, "invalid GGUF dimensions")
        pos += 12 + n
        *shape, kind, offset = struct.unpack_from(f"<{dim}QIQ", src, pos)
        pos += 8*dim + 12
        if name == b"output.weight":
            require(kind == Q8_0 and shape == [HIDDEN, VOCAB], "expected Q8_0 output head")
            head = offset
    row = HIDDEN//32*34
    base = (pos+alignment-1) & -alignment
    require(head is not None and base + head + VOCAB*row <= len(src), "missing or short output head")
    start = base + head
    selected = bytearray(row*len(ids))
    for i, token in enumerate(ids):
        selected[i*row:(i+1)*row] = src[start+token*row:start+(token+1)*row]
    return [("d2t", [len(ids)], I64, struct.pack(f"<{len(ids)}q", *ids)),
            ("output.weight", [HIDDEN, len(ids)], Q8_0, selected)]


def metadata(d, fields):
    # Basalt names the completed layers. llama.cpp reads the next layer's
    # attention input, matching conversion/qwen.py for Qwen4-35B-A3B.
    require(d["layers"] == 5 and d["target_layers"] == [19, 23, 27, 31, 35] and
            d["heads"]*d["head_dim"] == HIDDEN and 0 <= d["mask_token_id"] < VOCAB,
            "expected a matching Qwen4-35B-A3B DFlash2 model")
    for key, value in {
        "general.architecture": "dflash",
        "general.type": "model",
        "general.name": "Qwen4-35B-A3B DFlash2",
        "dflash.target_feature_tap": "attn_input",
    }.items():
        fields[key] = struct.pack("<I", STRING) + string(value)
    fields["tokenizer.ggml.mask_token_id"] = struct.pack("<II", UINT, d["mask_token_id"])
    for name, value in {
        "context_length": d["window"], "embedding_length": HIDDEN,
        "block_count": d["layers"], "feed_forward_length": d["ff"],
        "attention.head_count": d["heads"], "attention.head_count_kv": d["kv_heads"],
        "attention.key_length": d["head_dim"], "attention.value_length": d["head_dim"],
        "attention.sliding_window": d["window"], "rope.dimension_count": d["head_dim"],
        "block_size": d["block"], "conv_kernel_size": 2, "conv_group_size": d["conv_group"],
        "selector_rank": d["rank"], "selector_top_k": d["top_k"],
    }.items():
        fields["dflash."+name] = struct.pack("<II", UINT, value)
    fields["dflash.rope.freq_base"] = struct.pack("<If", FLOAT, d["rope_theta"])
    fields["dflash.attention.layer_norm_rms_epsilon"] = struct.pack("<If", FLOAT, d["eps"])
    fields["dflash.attention.causal"] = struct.pack("<I?", BOOL, d["causal"])
    fields["dflash.attention.sliding_window_pattern"] = struct.pack("<IIQ", ARRAY, BOOL, d["layers"]) + bytes([1])*d["layers"]
    for key, values in {
        "target_layers": [i+1 for i in d["target_layers"]],
        "rope.dimension_sections": [d["head_dim"]//2, 0, 0, 0],
    }.items():
        fields["dflash."+key] = struct.pack("<IIQ", ARRAY, INT, len(values)) + struct.pack(f"<{len(values)}i", *values)
    return fields


def names(layers):
    result = {
        "candidate_selector.hidden_projection.weight": "selector_hidden.weight",
        "candidate_selector.predecessor_codebook": "selector_predecessor.weight",
        "candidate_selector.successor_codebook": "selector_successor.weight",
        "fc.weight": "fc.weight", "hidden_norm.weight": "enc.output_norm.weight",
        "norm.weight": "output_norm.weight",
    }
    for i in range(layers):
        for suffix, name in {
            "input_layernorm": "attn_norm", "post_attention_layernorm": "ffn_norm",
            "self_attn.q_proj": "attn_q", "self_attn.k_proj": "attn_k",
            "self_attn.v_proj": "attn_v", "self_attn.o_proj": "attn_output",
            "self_attn.k_norm": "attn_k_norm", "self_attn.q_norm": "attn_q_norm",
            "mlp.down_proj": "ffn_down", "mlp.gate_proj": "ffn_gate", "mlp.up_proj": "ffn_up",
            "attention_conv.kernel_projection": "attn_conv_proj",
            "mlp_conv.kernel_projection": "ffn_conv_proj",
        }.items():
            result[f"layers.{i}.{suffix}.weight"] = f"blk.{i}.{name}.weight"
        result[f"layers.{i}.attention_conv.base_kernel"] = f"blk.{i}.attn_conv_base"
        result[f"layers.{i}.mlp_conv.base_kernel"] = f"blk.{i}.ffn_conv_base"
    return result


def write(out, pack, offset, d, fields, extra=()):
    tensors = d["tensors"]
    mapping = names(d["layers"])
    require(tensors.keys() == mapping.keys(), "unexpected DFlash2 tensor set")
    out.write(struct.pack("<4sIQQ", b"GGUF", 3, len(tensors)+len(extra), len(fields)))
    for key, raw in fields.items():
        out.write(string(key) + raw)
    records = []
    position = 0
    for original, t in sorted(tensors.items(), key=lambda pair: pair[1]["offset"]):
        shape = t["shape"]
        count = math.prod(shape)
        require(1 <= len(shape) <= 3 and min(shape) > 0 and
                0 <= t["offset"] < t["offset"] + t["bytes"] <= d["bytes"], original)
        if t["type"] == "Q8_0":
            require(shape[-1] % 32 == 0 and t["bytes"] == count//32*34, original)
            kind = Q8_0
        else:
            require(t["type"] == "BF16" and t["bytes"] == 2*count, f"expected Q8_0 or BF16 for {original}")
            # GGML's CPU norm and grouped convolution add use F32.
            kind = BF16 if len(shape) == 2 else F32
        out.write(string(mapping[original]) + struct.pack(f"<I{len(shape)}QIQ",
                  len(shape), *reversed(shape), kind, position))
        records.append((offset + t["offset"], t["bytes"], kind))
        position += (t["bytes"]*(2 if kind == F32 else 1) + 31) & ~31
    for name, dimensions, kind, data in extra:
        out.write(string(name) + struct.pack(f"<I{len(dimensions)}QIQ",
                  len(dimensions), *dimensions, kind, position))
        position += (len(data)+31) & ~31
    out.write(bytes(-out.tell() % 32))
    start = out.tell()
    for absolute, length, kind in records:
        pack.seek(absolute)
        while length:
            n = min(1 << 20, length)
            data = pack.read(n)
            require(len(data) == n, "incomplete draft tensor")
            if kind == F32:
                wide = bytearray(2*n)
                wide[2::4], wide[3::4] = data[::2], data[1::2]
                data = wide
            out.write(data)
            length -= n
        out.write(bytes(-out.tell() % 32))
    for _, _, _, data in extra:
        out.write(data)
        out.write(bytes(-out.tell() % 32))
    require(out.tell() == start + position, "incorrect GGUF size")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tier", action="store_true", help="embed the first draft vocabulary tier and target Q8_0 rows")
    parser.add_argument("pack", type=Path)
    parser.add_argument("target", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if args.output.exists():
        parser.error("output already exists")
    with args.pack.open("rb") as pack, args.target.open("rb") as target:
        sections, d = section(pack)
        with mmap.mmap(target.fileno(), 0, access=mmap.ACCESS_READ) as src:
            fields, directory = target_header(src)
            fields = metadata(d, fields)
            extra = tier(pack, sections, src, directory) if args.tier else []
        with NamedTemporaryFile(dir=args.output.parent) as out:
            write(out, pack, sections[b"dflash2"][0], d, fields, extra)
            out.flush()
            os.link(out.name, args.output)
            print(f"{args.output} {out.tell()} bytes, {len(d['tensors'])+len(extra)} tensors")


if __name__ == "__main__":
    main()
