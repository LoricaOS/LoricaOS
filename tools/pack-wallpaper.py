#!/usr/bin/env python3
"""Use the PNG Sub filter on staged wallpapers for fast, independent rows."""
from io import BytesIO
from pathlib import Path
import struct
import sys
import zlib

from PIL import Image


def encode(path):
    original = path.read_bytes()
    with Image.open(BytesIO(original)) as image:
        # Only the bundled non-interlaced 8-bit RGB format. Leave other
        # assets alone, including animated PNGs with additional frames.
        if (image.format != "PNG" or image.mode != "RGB" or image.is_animated
                or original[24:29] != bytes((8, 2, 0, 0, 0))):
            return
        image.verify()
    with Image.open(BytesIO(original)) as image:
        size = image.size
        pixels = image.tobytes()

    stride = size[0] * 3
    rows = bytearray()
    for offset in range(0, len(pixels), stride):
        row = pixels[offset:offset + stride]
        rows += b"\x01" + row[:3]
        rows += bytes((x - left) & 255 for x, left in zip(row[3:], row))
    payload = b"IDAT" + zlib.compress(rows, 8)

    # Preserve colour profiles, resolution and all other metadata verbatim.
    new = bytearray(original[:8])
    pos = 8
    while pos < len(original):
        length, kind = struct.unpack_from(">I4s", original, pos)
        if kind != b"IDAT":
            new += original[pos:pos + length + 12]
        elif payload:
            new += struct.pack(">I", len(payload) - 4) + payload
            new += struct.pack(">I", zlib.crc32(payload))
            payload = None
        pos += length + 12
    with Image.open(BytesIO(new)) as check:
        if check.size != size or check.mode != "RGB" or check.tobytes() != pixels:
            raise ValueError(f"{path}: PNG round trip failed")
    path.write_bytes(new)


if __name__ == "__main__":
    for name in sys.argv[1:]:
        encode(Path(name))
