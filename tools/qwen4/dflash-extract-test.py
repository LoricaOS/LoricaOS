#!/usr/bin/env python3
"""Small GGUF fixtures for the Qwen4 DFlash2 extractor. No weights needed."""
from io import BytesIO
import json
from pathlib import Path
import runpy
from struct import pack, unpack
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

extract = runpy.run_path(str(Path(__file__).with_name("dflash-extract.py")))


def text(raw):
    return pack("<Q", len(raw)) + raw


def read_string(stream):
    return stream.read(unpack("<Q", stream.read(8))[0])


def draft():
    # Tiny synthetic tensors exercise the actual 81-name mapping. Distinct
    # bytes detect an offset error or a swapped gate/up or selector table.
    tensors, payload = {}, bytearray()
    for i, name in enumerate(extract["names"](5), 1):
        if name == "fc.weight":
            shape, dtype, data = [3, 32], "Q8_0", bytes(range(102))
        elif name == "norm.weight":
            shape, dtype, data = [2], "BF16", bytes.fromhex("803f20c0")
        elif name.endswith(".base_kernel"):
            shape, dtype, data = [2, 2, 1], "BF16", bytes.fromhex("003f")*4
        else:
            shape, dtype, data = [2, 3], "BF16", bytes([i])*12
        tensors[name] = dict(shape=shape, type=dtype, bytes=len(data), offset=len(payload))
        payload += data
    d = dict(section="dflash2", format="tensors", bytes=len(payload), layers=5, heads=16,
             kv_heads=2, head_dim=128, target_layers=[19, 23, 27, 31, 35], block=8,
             window=2048, causal=True, rank=256, top_k=16, mask_token_id=248077,
             ff=6144, conv_group=16, rope_theta=1e7, eps=1e-6, tensors=tensors)
    return d, payload


def bas(path, d, payload, tier=b""):
    meta = json.dumps({"dflash2": d}).encode()
    with path.open("wb") as f:
        tail = 65536 + len(payload) + len(meta)
        f.write(pack("<8sIIQ40x", b"BASALTMF", 2, 2 + bool(tier), tail + len(tier)))
        f.write(pack("<64sQQ48x", b"dflash2", 65536, len(payload)))
        f.write(pack("<64sQQ48x", b"meta", 65536+len(payload), len(meta)))
        if tier:
            f.write(pack("<64sQQ48x", b"mtp/draft_vocab", tail, len(tier)))
        f.seek(65536)
        f.write(payload)
        f.write(meta)
        f.write(tier)


class TestExtract(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.pack, self.target, self.out = [Path(directory.name)/x for x in ("pack", "target", "out")]
        self.d, self.payload = draft()
        self.tokens = (pack("<IIQ", 9, 8, 248320) + text(b"\xff") + text(b"")*248319)
        self.target.write_bytes(pack("<4sIQQ", b"GGUF", 3, 0, 3) +
                                text(b"general.architecture") + pack("<I", 8) + text(b"qwen4exp") +
                                text(b"tokenizer.ggml.tokens") + self.tokens +
                                text(b"tokenizer.ggml.mask_token_id") + pack("<II", 4, 12))

    def convert(self, tier=b""):
        bas(self.pack, self.d, self.payload, tier)
        args = ["extract", str(self.pack), str(self.target), str(self.out)]
        if tier:
            args.append("--tier")
        with patch.object(sys, "argv", args):
            extract["main"]()

    def test_layout(self):
        self.convert()
        buf = BytesIO(self.out.read_bytes())
        magic, version, count, keys = unpack("<4sIQQ", buf.read(24))
        self.assertEqual((magic, version, count), (b"GGUF", 3, 81))
        fields, _ = extract["target_header"](self.target.read_bytes())
        self.assertEqual(fields["tokenizer.ggml.tokens"], self.tokens)
        fields = extract["metadata"](self.d, fields)
        self.assertEqual(keys, len(fields))
        self.assertEqual(fields["tokenizer.ggml.mask_token_id"], pack("<II", 4, 248077))
        self.assertEqual(fields["dflash.target_layers"], pack("<IIQ5i", 9, 5, 5, 20, 24, 28, 32, 36))
        self.assertEqual(fields["dflash.target_feature_tap"], pack("<I", 8)+text(b"attn_input"))
        self.assertEqual(fields["dflash.rope.dimension_sections"], pack("<IIQ4i", 9, 5, 4, 64, 0, 0, 0))
        for _ in range(keys):
            raw = fields.pop(read_string(buf).decode())
            self.assertEqual(buf.read(len(raw)), raw)
        rows = {}
        for _ in range(count):
            name = read_string(buf).decode()
            n, = unpack("<I", buf.read(4))
            shape = unpack(f"<{n}Q", buf.read(8*n))
            kind, offset = unpack("<IQ", buf.read(12))
            self.assertEqual(offset % 32, 0)
            rows[name] = shape, kind, offset
        self.assertEqual(len(rows), count)
        base = (buf.tell() + 31) & ~31
        for name, shape, kind, data in (
            ("fc.weight", (32, 3), 8, bytes(range(102))),
            ("output_norm.weight", (2,), 0, pack("<2f", 1, -2.5)),
            ("blk.2.ffn_conv_base", (1, 2, 2), 0, pack("<4f", *[.5]*4)),
            ("selector_predecessor.weight", (3, 2), 30, bytes([2])*12),
            ("selector_successor.weight", (3, 2), 30, bytes([3])*12),
        ):
            sizes, typ, offset = rows[name]
            self.assertEqual((sizes, typ), (shape, kind))
            buf.seek(base+offset)
            self.assertEqual(buf.read(len(data)), data)

    def test_tier(self):
        # A sparse target with a nonzero tensor offset. Give the selected
        # rows distinct tags, and seed a second tier after the first descent.
        ids = [i*25 for i in range(16)] + [248319]
        target = bytearray(self.target.read_bytes())
        target[8:16] = pack("<Q", 1)
        target += text(b"output.weight") + pack("<IQQIQ", 2, 2048, 248320, 8, 64)
        base = ((len(target)+31) & ~31) + 64
        rows = [bytes([i+1])*2176 for i in range(len(ids))]
        with self.target.open("wb") as f:
            f.write(target)
            for token, data in zip(ids, rows):
                f.seek(base + token*2176)
                f.write(data)
        self.convert(pack("<19i", *ids, 3, 1200))
        data = self.out.read_bytes()
        self.assertEqual(unpack("<Q", data[8:16])[0], 83)
        self.assertIn(text(b"d2t") + pack("<IQI", 1, 17, 27), data)
        self.assertIn(text(b"output.weight") + pack("<IQQI", 2, 2048, 17, 8), data)
        self.assertTrue(data.endswith(pack("<17q", *ids) + bytes(24) + b"".join(rows)))

    def test_bad_tier(self):
        for final in (15, 248320):
            with self.subTest(final=final), self.assertRaisesRegex(ValueError, "invalid first vocabulary tier"):
                self.convert(pack("<17i", *range(16), final))
            self.assertFalse(self.out.exists())

    def test_bad_layout(self):
        t = self.d["tensors"]["fc.weight"]
        for field, value in (("type", "NVFP4_PLANES"), ("bytes", 101), ("offset", -1), ("offset", len(self.payload))):
            with self.subTest(field=field), patch.dict(t, {field: value}), self.assertRaises(ValueError):
                self.convert()
            self.assertFalse(self.out.exists())
        del self.d["tensors"]["layers.4.mlp.gate_proj.weight"]
        with self.assertRaisesRegex(ValueError, "tensor set"):
            self.convert()
        self.assertFalse(self.out.exists())

    def test_existing_output_untouched(self):
        self.out.write_bytes(b"keep")
        with patch("sys.stderr"), self.assertRaises(SystemExit):
            self.convert()
        self.assertEqual(self.out.read_bytes(), b"keep")


if __name__ == "__main__":
    unittest.main()
