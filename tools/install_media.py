"""Decode factory snapshots from both raw and indexed x86 live images."""

import hashlib
import struct
import zlib

import packed_disk


def install_snapshot(module, live_blocks=None):
    """Validate the same bounded installation template as libinstall."""
    esp = 8 << 20
    header = module[:512]
    data = module[512:]
    if len(header) != 512 or header[:8] not in (b"LORINST3", b"LORINST4") or any(header[84:]):
        raise ValueError("missing installation template")
    blocks, = struct.unpack_from("<I", header, 8)
    expected_live, = struct.unpack_from("<I", header, 48)
    if live_blocks is not None and expected_live != live_blocks:
        raise ValueError("live and installation root sizes differ")
    size = esp + blocks * 4096
    if not 0 < blocks <= expected_live <= 32768 or not data or len(data) % 512 or len(data) > size:
        raise ValueError("invalid installation template size")
    if header[:8] == b"LORINST4":
        if len(data) != size:
            raise ValueError("wrong indexed installation template length")
        expanded = data
    else:
        stream = zlib.decompressobj()
        try:
            expanded = stream.decompress(data, size + 1)
        except zlib.error as exc:
            raise ValueError("invalid compressed installation template") from exc
        if (len(expanded) != size or not stream.eof or
                len(stream.unused_data) >= 512 or any(stream.unused_data)):
            raise ValueError("invalid installation stream length or padding")
    digest = hashlib.sha256(header[:52])
    digest.update(expanded)
    if digest.digest() != header[52:84]:
        raise ValueError("installation template checksum mismatch")
    if struct.unpack_from("<I", expanded, esp + 1028)[0] != blocks:
        raise ValueError("factory filesystem size differs from descriptor")
    return expanded[:esp], expanded[esp:]


def read_modules(live, module):
    """Read private ISO extracts and resolve shared blocks against pristine bytes."""
    root = packed_disk.unpack(live.read_bytes())
    second = packed_disk.unpack(module.read_bytes(), root)
    if len(root) < 4096:
        raise ValueError("short live root")
    live_blocks, = struct.unpack_from("<I", root, 1028)
    return root, *install_snapshot(second, live_blocks)
