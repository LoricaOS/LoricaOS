"""Aegis indexed disks. Keep this layout in sync with drivers/packed_disk.c."""

import ctypes
import ctypes.util
from functools import lru_cache
import struct

MAGIC = b"AEGISRD1"
FEATURE = b"Aegis:boot:" + MAGIC + b"\0"
CHUNK = 65536
LIMIT = 256 << 20
REFERENCE = 1 << 31


@lru_cache(maxsize=1)
def lz4():
    name = ctypes.util.find_library("lz4")
    if not name:
        raise RuntimeError("indexed boot images require liblz4 on the build host")
    library = ctypes.CDLL(name)
    library.LZ4_compress_HC.argtypes = [ctypes.c_char_p, ctypes.c_void_p,
                                       ctypes.c_int, ctypes.c_int, ctypes.c_int]
    library.LZ4_compress_HC.restype = ctypes.c_int
    library.LZ4_decompress_safe.argtypes = [ctypes.c_char_p, ctypes.c_void_p,
                                           ctypes.c_int, ctypes.c_int]
    library.LZ4_decompress_safe.restype = ctypes.c_int
    return library


def chunks(data):
    head = len(data) % CHUNK
    if head:
        yield data[:head]
    for pos in range(head, len(data), CHUNK):
        yield data[pos:pos + CHUNK]


def pack(data, base=None):
    if not 0 < len(data) <= LIMIT or len(data) % 512:
        raise ValueError("expected whole sectors up to 256 MiB")
    # Equality is over the complete plaintext, including padding. A reference
    # always denotes a block in the original, immutable first module.
    shared = {} if base is None else {b: i for i, b in enumerate(chunks(base))}
    buffer = ctypes.create_string_buffer(CHUNK)
    sizes, payload = [], bytearray()
    for block in chunks(data):
        if not block.strip(b"\0"):
            sizes.append(0)
        elif block in shared:
            sizes.append(REFERENCE | shared[block])
        else:
            n = lz4().LZ4_compress_HC(block, buffer, len(block), len(block) - 1, 12)
            encoded = buffer[:n] if n > 0 else block
            sizes.append(len(encoded))
            payload.extend(encoded)
    return struct.pack("<8sII%dI" % len(sizes), MAGIC, len(data), CHUNK, *sizes) + payload


def unpack(data, base=None):
    """Read either generation. Never interpret a malformed index as raw."""
    if not data.startswith(MAGIC):
        return data
    if len(data) < 16:
        raise ValueError("short disk header")
    size, block = struct.unpack_from("<II", data, 8)
    if not 0 < size <= LIMIT or size % 512 or block != CHUNK:
        raise ValueError("invalid packed disk geometry")
    count = (size + CHUNK - 1) // CHUNK
    pos = 16 + 4 * count
    if pos > len(data):
        raise ValueError("short disk index")
    shared = [] if base is None else list(chunks(base))
    buffer = ctypes.create_string_buffer(CHUNK)
    out = bytearray()
    for i, n in enumerate(struct.unpack_from("<%dI" % count, data, 16)):
        length = CHUNK if i else size - CHUNK * (count - 1)
        if n & REFERENCE:
            index = n & ~REFERENCE
            if index >= len(shared) or len(shared[index]) != length:
                raise ValueError("invalid block reference")
            out.extend(shared[index])
            continue
        if n > length or pos + n > len(data):
            raise ValueError("invalid block size")
        if n == 0:
            out.extend(bytes(length))
        elif n == length:
            out.extend(data[pos:pos+n])
        else:
            if lz4().LZ4_decompress_safe(data[pos:pos+n], buffer, n, length) != length:
                raise ValueError("corrupt LZ4 block")
            out.extend(buffer[:length])
        pos += n
    if pos != len(data):
        raise ValueError("trailing disk data")
    return bytes(out)


def extract_live(iso, destination):
    """Give ext2 tools a regular image for either ISO generation."""
    import subprocess
    import tempfile
    from pathlib import Path
    with tempfile.TemporaryDirectory() as directory:
        module = Path(directory) / "rootfs.img"
        subprocess.run(["xorriso", "-osirrox", "on", "-indev", iso, "-extract",
                        "/boot/rootfs.img", module], capture_output=True, check=True, timeout=30)
        destination.write_bytes(unpack(module.read_bytes()))
