#!/usr/bin/env python3
"""python3 tools/test-disk-layout.py — only regular, temporary disk images.

Requires a C compiler, mtools and fsck.fat or macOS fsck_msdos. No kernel,
GUI, devices, mounts, elevated privileges or existing image paths involved.
"""
import ctypes as c
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib


SECTOR, START, TAIL = 512, 2048, 33
MIN, MAX = 34*2048, 1 << 32
SERIAL = 0x1234abcd
IDS = bytes(range(32))
BASIC = uuid.UUID('ebd0a0a2-b9e5-4433-87c0-68b6b72699c7').bytes_le
IO = c.CFUNCTYPE(c.c_int, c.c_void_p, c.c_uint64, c.c_uint32, c.c_void_p, c.c_int)


class Disk(c.Structure):
    _fields_ = [('io', IO), ('ctx', c.c_void_p), ('sectors', c.c_uint64)]


def compile_layout(tmp):
    source = Path(__file__).resolve().parents[1]/'user/bin/disk-utility/layout.c'
    lib = tmp/'layout.so'
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-Wall', '-Wextra', '-Werror',
                    '-O2', '-fPIC', '-dynamiclib' if sys.platform == 'darwin' else '-shared',
                    source, '-o', lib], check=True)
    api = c.CDLL(str(lib))
    api.layout_create.argtypes = [c.POINTER(Disk), c.c_char_p]
    api.layout_delete.argtypes = [c.POINTER(Disk), c.c_uint64, c.c_uint64]
    api.layout_format.argtypes = [*api.layout_delete.argtypes, c.c_uint32]
    for fn in (api.layout_create, api.layout_delete, api.layout_format):
        fn.restype = c.c_char_p
    return api


class Image:
    def __init__(self, api, file, sectors):
        self.api, self.fd, self.sectors = api, file.fileno(), sectors
        self.count = sectors-START-TAIL
        file.truncate(sectors*SECTOR)

    def read(self, lba, n=1):
        data = os.pread(self.fd, n*SECTOR, lba*SECTOR)
        assert len(data) == n*SECTOR
        return data

    def write(self, lba, data):
        assert os.pwrite(self.fd, data, lba*SECTOR) == len(data)

    def maps(self):
        return [(0, self.read(0, 34)), (self.sectors-TAIL, self.read(self.sectors-TAIL, TAIL))]

    def call(self, op, *args, refuse=False, fault=None, sectors=None):
        """Fail a particular call, including positive (short) or silent bad writes."""
        trace, errors = [], []

        @IO
        def io(ctx, lba, n, buf, write):
            try:
                assert 0 <= n <= 32 and lba+n <= self.sectors
                assert write in (0, 1) and bool(buf) == bool(n)
                trace.append(('flush' if not n else 'write' if write else 'read', lba, n))
                inject = fault[1] if fault and len(trace) == fault[0] else None
                if inject == -1 or (inject == 1 and not n):
                    return inject
                # Also exercise callbacks that report a positive short
                # count after physically transferring only a prefix.
                length = n*SECTOR//2 if inject == 1 else n*SECTOR
                if not n:
                    os.fsync(self.fd)
                elif write:
                    data = c.string_at(buf, length)
                    if inject == 'corrupt':
                        data = data[:-1] + bytes([data[-1] ^ 1])
                    # Keep the 2 TiB boundary image sparse.
                    if self.sectors != MAX or self.read(lba, n) != data:
                        self.write(lba, data)
                else:
                    c.memmove(buf, self.read(lba, n), length)
                return 1 if inject == 1 else 0
            except BaseException as exc:  # never let ctypes discard a test failure
                errors.append(exc)
                return -1

        disk = Disk(io, None, self.sectors if sectors is None else sectors)
        if not args:
            args = {'create': (IDS,), 'delete': (START, self.count),
                    'format': (START, self.count, SERIAL)}[op]
        result = getattr(self.api, 'layout_'+op)(c.byref(disk), *args)
        if errors:
            raise errors[0]
        if refuse or fault:
            assert result, (op, fault, 'unexpected success')
            if refuse:
                assert not any(t[0] == 'write' for t in trace), (op, result)
            if fault and fault[1] != 'corrupt':
                assert len(trace) == fault[0], (op, fault, 'did not stop at first failure')
        else:
            assert result is None, (op, result)
            check_barriers(trace)
        return trace


def check_barriers(trace):
    dirty, unchecked = set(), set()
    flushed = False
    for kind, lba, n in trace:
        blocks = range(lba, lba+n)
        if kind == 'flush':
            flushed = True
            unchecked.update(dirty)
            dirty.clear()
        elif kind == 'write':
            assert flushed and unchecked.isdisjoint(blocks)
            dirty.update(blocks)
        else:
            assert dirty.isdisjoint(blocks)
            unchecked.difference_update(blocks)
    assert flushed and not dirty and not unchecked


def check_gpt(image, empty=False):
    last = image.sectors-1
    mbr = image.read(0)
    assert mbr[:446] == bytes(446) and mbr[462:] == bytes(48)+b'\x55\xaa'
    assert mbr[446:454] == bytes.fromhex('00 00 02 00 ee ff ff ff')
    assert struct.unpack_from('<II', mbr, 454) == (1, last)
    disk_id = uuid.UUID(bytes_le=IDS[:16], version=4).bytes_le
    entry = bytearray(16384)
    if not empty:
        part_id = uuid.UUID(bytes_le=IDS[16:], version=4).bytes_le
        struct.pack_into('<16s16sQQQ72s', entry, 0, BASIC, part_id, START, last-33, 0,
                         'LoricaOS Data'.encode('utf-16le'))
    for own, other, table in ((1, last, 2), (last, 1, last-32)):
        h = bytearray(image.read(own))
        crc, = struct.unpack_from('<I', h, 16)
        struct.pack_into('<I', h, 16, 0)
        assert zlib.crc32(h[:92]) == crc and not any(h[92:])
        assert struct.unpack_from('<8sIIIIQQQQ16sQIII', h) == (
            b'EFI PART', 65536, 92, 0, 0, own, other, 34, last-33, disk_id, table,
            128, 128, zlib.crc32(entry))
        assert image.read(table, 32) == entry


def check_fat(image):
    boot = image.read(START)
    assert boot[510:] == b'\x55\xaa' and boot[82:90] == b'FAT32   '
    spc = boot[13]
    assert spc in (1, 2, 4, 8, 16, 32, 64)
    assert struct.unpack_from('<HBHBHHBH', boot, 11) == (512, spc, 32, 2, 0, 0, 248, 0)
    hidden, count, fat = struct.unpack_from('<III', boot, 28)
    assert (hidden, count) == (START, image.count)
    assert struct.unpack_from('<HHIHH', boot, 40) == (0, 0, 2, 1, 6)
    assert struct.unpack_from('<BI', boot, 66) == (0x29, SERIAL)
    assert image.read(START, 3) == image.read(START+6, 3)
    clusters = (count-32-2*fat)//spc
    assert 65525 <= clusters <= 0x0fffffee and clusters+2 <= fat*128
    info = image.read(START+1)
    assert info[:4] == b'RRaA' and info[-4:] == b'\0\0\x55\xaa'
    assert struct.unpack_from('<4sII', info, 484) == (b'rrAa', clusters-1, 3)
    for lba in (START+32, START+32+fat):
        first = image.read(lba)
        assert struct.unpack_from('<III', first) == (0x0ffffff8, 0x0fffffff, 0x0fffffff)
        assert not any(first[12:]) and not any(image.read(lba+fat-1))
        if image.sectors != MAX:
            assert image.read(lba+1, fat-1) == bytes((fat-1)*512)
    root = START+32+2*fat
    assert image.read(root, spc) == bytes(spc*512)
    return root+spc


def external_check(image, tmp):
    fat, payload = tmp/'partition', tmp/'input'
    with fat.open('wb') as f:
        f.write(image.read(START, image.count))
    fsck = shutil.which('fsck.fat') or 'fsck_msdos'
    subprocess.run([fsck, '-n', fat], check=True, timeout=30)
    payload.write_bytes(bytes(range(256))*67)
    subprocess.run(['mcopy', '-i', fat, payload, '::/REPORT.BIN'], check=True, timeout=30)
    output = subprocess.check_output(['mcopy', '-i', fat, '::/REPORT.BIN', '-'], timeout=30)
    assert output == payload.read_bytes()
    subprocess.run([fsck, '-n', fat], check=True, timeout=30)


def reject_maps(image):
    for lba in (0, 1, 2, 33, image.sectors-33, image.sectors-2, image.sectors-1):
        image.write(lba, bytes(511)+b'!')
        image.call('create', refuse=True)
        image.write(lba, bytes(512))
    for ids in (None, bytes(32), IDS[:16]*2, IDS[:16]+bytes(16)):
        image.call('create', ids, refuse=True)
    image.write(64, b'\x01CD001')
    image.call('create', refuse=True)
    image.write(64, bytes(512))
    for size in (0, 1, MIN-1, MAX+1, 2**64-1):
        for op in ('create', 'delete', 'format'):
            assert not image.call(op, sectors=size, refuse=True)
    image.call('create')
    image.call('create', refuse=True)
    for start, count in ((START+1, image.count), (START, image.count-1), (0, 0),
                         (2**64-1, 1), (START, 2**64-1)):
        image.call('format', start, count, SERIAL, refuse=True)
        image.call('delete', start, count, refuse=True)

    original = image.maps()

    def refuse():
        for op in ('create', 'delete', 'format'):
            image.call(op, refuse=True)
        for lba, data in original:
            image.write(lba, data)

    def write_header(lba, h):
        struct.pack_into('<I', h, 16, 0)
        struct.pack_into('<I', h, 16, zlib.crc32(h[:92]))
        image.write(lba, h)

    last = image.sectors-1
    for lba, offset in ((0, 466), (0, 458), (0, 510), (1, 16), (last, 16),
                        (2, 88), (last-1, 511), (last, 511)):
        data = bytearray(image.read(lba))
        data[offset] ^= 1
        image.write(lba, data)
        refuse()

    # Checksummed but wrong header addresses, usable bounds and array dimensions.
    for lba, offset in ((1, 24), (last, 32), (1, 40), (last, 48),
                        (last, 56), (1, 72), (last, 80)):
        h = bytearray(image.read(lba))
        struct.pack_into('<Q', h, offset, 2**64-1)
        write_header(lba, h)
        refuse()

    # Otherwise checksummed foreign/system/read-only or inconsistent maps.
    for offset, value, backup_only in (
            (0, uuid.UUID('c12a7328-f81f-11d2-ba4b-00a0c93ec93b').bytes_le, False),
            (0, uuid.UUID('a3618f24-0c76-4b3d-0001-000000000000').bytes_le, False),
            (0, uuid.UUID('0fc63daf-8483-4772-8e79-3d69d8477de4').bytes_le, False),
            (16, bytes(16), False), (16, uuid.uuid4().bytes_le, True),
            (32, struct.pack('<Q', START+1), False), (40, struct.pack('<Q', last), False),
            (48, struct.pack('<Q', 1 << 60), False), (48, b'\x01', False),
            (56, b'X', False), (127*128, BASIC, False)):
        for header, table in ((1, 2), (last, last-32)):
            if backup_only and header == 1:
                continue
            entries = bytearray(image.read(table, 32))
            entries[offset:offset+len(value)] = value
            image.write(table, entries)
            h = bytearray(image.read(header))
            struct.pack_into('<I', h, 88, zlib.crc32(entries))
            write_header(header, h)
        refuse()
    image.call('delete')
    check_gpt(image, empty=True)
    image.call('format', refuse=True)
    image.call('delete', refuse=True)
    image.write(last-1, b'x')
    image.call('create', refuse=True)


def fault_sweep(image):
    for op in ('create', 'format', 'delete'):
        before = image.maps()
        trace = image.call(op)
        for index, (kind, _, _) in enumerate(trace, 1):
            for code in (-1, 1, 'corrupt') if kind == 'write' else (-1, 1):
                for lba, data in before:
                    image.write(lba, data)
                image.call(op, fault=(index, code))
        for lba, data in before:
            image.write(lba, data)
        image.call(op)
        print(f'{op}: rejected failures at all {len(trace)} I/O steps and silent write corruption')


def lifecycle(image, tmp):
    # Stale bytes throughout both FATs/root on small disks; preserve data
    # outside the quick format, including the gap before the partition.
    image.write(START-1, b'g'*512)
    image.write(START, b'x'*(2 << 20))
    image.write(START+image.count-1, b'z'*512)
    image.call('create')
    check_gpt(image)
    assert image.read(START) == b'x'*512
    before = image.maps()
    trace = image.call('format')
    assert image.maps() == before
    end = check_fat(image)
    assert all(START <= lba and lba+n <= end for kind, lba, n in trace if kind == 'write')
    assert image.read(START-1) == b'g'*512
    assert image.read(START+image.count-1) == b'z'*512
    if image.sectors <= 65*2048:
        assert image.read(end) == b'x'*512
        external_check(image, tmp)
    boot = image.read(START)
    image.call('delete')
    check_gpt(image, empty=True)
    assert image.read(START) == boot
    image.call('create')
    check_gpt(image)


def main():
    if not __debug__:
        raise SystemExit('Run without -O; this test uses assertions.')
    with tempfile.TemporaryDirectory() as dirname:
        tmp = Path(dirname)
        api = compile_layout(tmp)
        for test in (reject_maps, fault_sweep):
            with tempfile.TemporaryFile(dir=tmp) as file:
                test(Image(api, file, MIN))
        for sectors in (MIN, 64*2048+17, 2**20, MAX):
            with tempfile.TemporaryFile(dir=tmp) as file:
                lifecycle(Image(api, file, sectors), tmp)
    print('disk layout: PASS (GPT, refusals, FAT32, mcopy, fsck, I/O faults, 34 MiB–2 TiB)')


if __name__ == '__main__':
    main()
