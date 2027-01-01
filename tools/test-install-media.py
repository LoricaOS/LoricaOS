#!/usr/bin/env python3
"""Check live ext2 and both factory formats without mounting disks."""
import hashlib
from pathlib import Path
import random
import runpy
import struct
import subprocess
import tempfile
import unittest
import zlib

from install_media import read_modules
import packed_disk

media = runpy.run_path(str(Path(__file__).with_name("build-install-media.py")))
snapshot = runpy.run_path(str(Path(__file__).with_name("check-release.py")))["install_snapshot"]


class InstallMedia(unittest.TestCase):
    def test_sector_header_and_shared_blocks(self):
        size = packed_disk.CHUNK
        noise = random.Random(42).randbytes(size)
        base = bytes(size) + noise + b"abcd" * (size // 4)
        raw = packed_disk.pack(base)
        zero, literal, compressed = struct.unpack_from("<3I", raw, 16)
        self.assertEqual((zero, literal), (0, size))
        self.assertTrue(0 < compressed < size)
        live = packed_disk.unpack(raw)
        self.assertEqual(live, base)
        data = b"!" * 512 + base
        archive = packed_disk.pack(data, live)
        ref = packed_disk.REFERENCE
        self.assertEqual(struct.unpack_from("<3I", archive, 20), (0, ref | 1, ref | 2))
        self.assertEqual(packed_disk.unpack(archive, live), data)
        self.assertEqual(packed_disk.unpack(base), base)
        with self.assertRaisesRegex(ValueError, "reference"):
            packed_disk.unpack(archive)

    def test_invalid_index(self):
        magic = packed_disk.MAGIC
        chunk = packed_disk.CHUNK
        head = struct.pack("<8sII", magic, 512, chunk)
        for invalid in (b"", bytes(511), bytes(513)):
            with self.assertRaises(ValueError):
                packed_disk.pack(invalid)
        for reason, bad in {
            "short": magic,
            "bad geometry": struct.pack("<8sII", magic, 511, chunk),
            "bad block size": struct.pack("<8sII", magic, 512, 4096),
            "empty": struct.pack("<8sII", magic, 0, chunk),
            "too large": struct.pack("<8sII", magic, packed_disk.LIMIT+512, chunk),
            "short index": head + bytes(3),
            "trailing bytes": head + bytes(5),
            "bad literal": head + struct.pack("<I", 513) + bytes(513),
            "short literal": head + struct.pack("<I", 512) + bytes(511),
            "bad length": head + struct.pack("<I", 1) + b"\xff",
            "missing block": head + struct.pack("<I", packed_disk.REFERENCE | 1),
            "wrong reference length": head + struct.pack("<I", packed_disk.REFERENCE),
        }.items():
            with self.subTest(reason=reason), self.assertRaises(ValueError):
                packed_disk.unpack(bad, bytes(chunk))

    def test_factory_round_trip(self):
        for indexed in (False, True):
            with self.subTest(indexed=indexed):
                self.check_factory_round_trip(with_music=False, indexed=indexed)

    def test_setup_music_is_live_only(self):
        for indexed in (False, True):
            with self.subTest(indexed=indexed):
                self.check_factory_round_trip(with_music=True, indexed=indexed)

    def check_factory_round_trip(self, *, with_music, indexed):
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            tree = tmp / "factory"
            (tree / "home/live/Pictures").mkdir(parents=True)
            (tree / "etc/aegis").mkdir(parents=True)
            if indexed and not with_music:
                # The factory must fit the files even if the indexed ISO
                # module is much smaller than the original ext2 prefix.
                (tree / "repeat").write_bytes(b"fixture\n" * (3 << 17))
            for name in ("passwd", "shadow", "group", "aegis/admin", "aegis/autologin"):
                (tree / "etc" / name).write_text("live\n")
            music = "/usr/share/loricaos/The-Far-Shore.mp3"
            marker = b"live-only audio fixture"
            if with_music:
                track = tree / music.lstrip("/")
                track.parent.mkdir(parents=True)
                track.write_bytes(marker * 4096)
                (track.parent / "keep").write_bytes(b"installed asset")
            root, esp = tmp / "root", tmp / "esp"
            kernel = tmp / "kernel"
            # A partial marker must never opt an older kernel into indexed disks.
            kernel.write_bytes(b"ELF" + (packed_disk.FEATURE if indexed else packed_disk.FEATURE[:-1]))
            subprocess.run(["mke2fs", "-q", "-t", "ext2", "-b", "4096",
                            "-E", "resize=536870912", "-d", tree,
                            root, "8M"], check=True)
            esp.write_bytes(b"EFI".ljust(8 << 20, b"\0"))
            full = root.read_bytes()
            root.write_bytes(full[:(len(full.rstrip(b"\0")) + 4095) // 4096 * 4096])
            before = root.read_bytes()
            media["iso"](kernel, root, esp, tmp)
            first, second = tmp / "rootfs.img", tmp / "esp.img"
            live, efi, installed = read_modules(first, second)
            self.assertEqual(live, full if indexed else before)
            self.assertEqual(first.read_bytes().startswith(packed_disk.MAGIC), indexed)
            self.assertEqual(second.read_bytes().startswith(packed_disk.MAGIC), indexed)
            self.assertLess(second.stat().st_size, esp.stat().st_size)
            module = packed_disk.unpack(second.read_bytes(), live)
            self.assertEqual(module[:8], b"LORINST4" if indexed else b"LORINST3")
            self.assertEqual(len(module) % 512, 0)
            if indexed:
                for offset in (12, 52, 84, 512, len(module)-1):
                    changed = bytearray(module)
                    changed[offset] ^= 1
                    with self.subTest(offset=offset), self.assertRaises(ValueError):
                        snapshot(changed)
                for bad in (module[:-512], module + bytes(512)):
                    with self.assertRaises(ValueError):
                        snapshot(bad)
            self.assertEqual(efi, esp.read_bytes())
            self.assertLess(len(installed), len(full))
            self.assertGreaterEqual(len(installed), len(before))
            with self.assertRaisesRegex(ValueError, "root sizes differ"):
                snapshot(module, len(full) // 4096 - 1)
            self.assertEqual(root.read_bytes(), before)
            if indexed and not with_music:
                # Repack an extracted module, including a switch to a
                # kernel that only understands conventional ramdisks.
                for fmt in (True, False):
                    working = tmp / ("repack" if fmt else "legacy")
                    working.mkdir()
                    kernel.write_bytes(b"ELF" + (packed_disk.FEATURE if fmt else b""))
                    media["iso"](kernel, first, esp, working)
                    reread, boot, factory = read_modules(working / "rootfs.img", working / "esp.img")
                    self.assertEqual(reread, full)
                    self.assertEqual(boot, efi)
                    self.assertEqual(len(factory), len(installed))
                    self.assertEqual((working / "rootfs.img").read_bytes().startswith(packed_disk.MAGIC), fmt)
            disk = tmp / "installed"
            disk.write_bytes(installed)
            subprocess.run(["e2fsck", "-fn", disk], check=True, capture_output=True)
            for path in ("/etc/aegis/autologin", music):
                stat = subprocess.check_output(["debugfs", "-R", "stat " + path, disk],
                                               stderr=subprocess.STDOUT)
                self.assertIn(b"File not found", stat)
            if with_music:
                self.assertGreaterEqual(before.find(marker), 0)
                self.assertEqual(installed.find(marker), -1, "music leaked into factory free space")
                kept = subprocess.check_output(["debugfs", "-R", "cat /usr/share/loricaos/keep", disk],
                                               stderr=subprocess.DEVNULL)
                self.assertEqual(kept, b"installed asset")

    def test_reject_bad_stream_even_with_valid_snapshot_digest(self):
        raw = bytearray((8 << 20) + 4096)
        struct.pack_into("<I", raw, (8 << 20) + 1028, 1)
        raw = bytes(raw)
        prefix = struct.pack("<8s11I", b"LORINST3", 1, *([0] * 9), 2)
        header = (prefix + hashlib.sha256(prefix + raw).digest()).ljust(512, b"\0")

        def pack(data):
            return header + data + bytes(-len(data) % 512)

        stream = zlib.compress(raw)
        good = pack(stream)
        self.assertEqual(b"".join(snapshot(good)), raw)
        for reason, bad in {
            "partial sector": good[:-1], "truncated": good[:-512],
            "trailer": pack(stream + b"x"), "extra sector": good + bytes(512),
            "second stream": pack(stream + stream), "reserved": good[:90] + b"x" + good[91:],
            "overrun": pack(zlib.compress(raw + b"x")), "short": pack(zlib.compress(raw[:-1])),
            "stale header digest": good[:12] + b"x" + good[13:],
            "wrong ESP": pack(zlib.compress(b"x" + raw[1:])),
            "wrong root": pack(zlib.compress(raw[:-1] + b"x")),
            "bad stream": pack(b"not zlib"), "old format": b"LORINST2" + good[8:],
            "empty live": good[:48] + bytes(4) + good[52:],
            "oversized live": good[:48] + struct.pack("<I", 32769) + good[52:],
        }.items():
            with self.subTest(reason=reason), self.assertRaises(ValueError):
                snapshot(bad)

    def test_reject_inconsistent_geometry_with_recomputed_digest(self):
        # A valid checksum must not let a factory image exceed the live
        # geometry or disagree with its own ext2 superblock.
        for blocks, live, superblock in ((2, 1, 2), (2, 3, 1), (1, 32769, 1)):
            with self.subTest(blocks=blocks, live=live, superblock=superblock):
                raw = bytearray((8 << 20) + blocks * 4096)
                struct.pack_into("<I", raw, (8 << 20) + 1028, superblock)
                prefix = struct.pack("<8s11I", b"LORINST3", blocks, *([0] * 9), live)
                header = prefix + hashlib.sha256(prefix + raw).digest()
                packed = zlib.compress(raw)
                module = header.ljust(512, b"\0") + packed + bytes(-len(packed) % 512)
                with self.assertRaisesRegex(ValueError, "size"):
                    snapshot(module, live)

    def test_disk_restores_zero_tail_without_changing_module(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            disk, module = root / "disk", root / "module"
            subprocess.run(["mke2fs", "-q", "-t", "ext2", "-b", "4096", disk, "8M"], check=True)
            full = disk.read_bytes()
            size = (len(full.rstrip(b"\0")) + 4095) // 4096 * 4096
            self.assertLess(size, len(full))
            module.write_bytes(full[:size])
            disk.unlink()
            self.assertEqual(media["expand"](module, disk), len(full) // 4096)
            self.assertEqual(disk.read_bytes(), full)
            self.assertEqual(module.read_bytes(), full[:size])

    def test_invalid_geometry_does_not_replace_output(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            disk, module = root / "disk", root / "module"
            disk.write_bytes(b"keep")
            block = bytearray(4096)
            for offset, n in ((1028, 2048), (1048, 2), (1056, 32768), (1080, 0xef53)):
                struct.pack_into("<I", block, offset, n)
            for offset, n in ((1028, 0), (1028, 32769), (1048, 1), (1056, 0), (1080, 0)):
                with self.subTest(offset=offset, value=n):
                    bad = block.copy()
                    struct.pack_into("<I", bad, offset, n)
                    module.write_bytes(bad)
                    with self.assertRaises(ValueError):
                        media["expand"](module, disk)
                    self.assertEqual(disk.read_bytes(), b"keep")
            module.write_bytes(block[:-1])
            with self.assertRaises(ValueError):
                media["expand"](module, disk)


if __name__ == "__main__":
    unittest.main()
