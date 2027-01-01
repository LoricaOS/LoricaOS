#!/usr/bin/env python3
"""Prepare immutable installation media. Never install the running live filesystem.

LORINST3 compresses the snapshot with zlib. LORINST4 stores the exact
snapshot after the descriptor on an indexed disk. Limine authenticates
both complete modules and libinstall checks the expanded factory digest.
"""

import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zlib
import packed_disk

BLOCK = 4096
ESP_SIZE = 8 * 1024 * 1024


def expand(root, image):
    """Restore the zero tail omitted from a live module before disk use."""
    return restore(packed_disk.unpack(root.read_bytes()), image)


def restore(data, image):
    if len(data) < BLOCK or len(data) % BLOCK:
        raise ValueError("expected whole 4096-byte ext2 blocks")
    blocks = struct.unpack_from("<I", data, 1024 + 4)[0]
    if (not 0 < blocks <= 32768 or len(data) > blocks * BLOCK or
            data[1080:1082] != b"\x53\xef" or
            struct.unpack_from("<I", data, 1024 + 24)[0] != 2 or
            struct.unpack_from("<I", data, 1024 + 32)[0] != 32768):
        raise ValueError("expected a single-group ext2 image")
    image.write_bytes(data)
    os.truncate(image, blocks * BLOCK)
    return blocks


def build(root, esp, output, *, indexed=False, raw_live=None):
    if esp.stat().st_size != ESP_SIZE:
        raise ValueError("expected an 8 MiB EFI system partition")
    with tempfile.TemporaryDirectory() as tmp:
        image = Path(tmp) / "install.img"
        source = packed_disk.unpack(root.read_bytes())
        live_blocks = restore(source, image)
        # Take both views from the same checked bytes, before debugfs
        # edits the private factory image. The input may itself be indexed.
        if indexed:
            live = source.ljust(live_blocks * BLOCK, b"\0")
        elif raw_live is not None:
            raw_live.write_bytes(source)
        # Use the last nonzero block of the expanded image. An extracted
        # module can occupy far fewer bytes than the files it contains.
        prefix = len(source.rstrip(b"\0"))
        del source
        debugfs = os.environ.get("DEBUGFS", "debugfs")
        # Unlinks record deletion times even in the freed inode slots that
        # e2image copies. Use the live filesystem's creation time for every
        # edit, including when this script is invoked independently of make.
        with image.open("rb") as src:
            src.seek(1024 + 264)  # ext2 s_mkfs_time
            epoch, = struct.unpack("<I", src.read(4))
        env = dict(os.environ, LC_ALL="C", TZ="UTC", DEBUGFS_PAGER="cat",
                   SOURCE_DATE_EPOCH=str(epoch or 1), E2FSPROGS_FAKE_TIME=str(epoch or 1),
                   E2FSCK_TIME=str(epoch or 1))

        def fs(command):
            return subprocess.check_output(
                [debugfs, "-w", "-R", command, image], stderr=subprocess.STDOUT,
                env=env, text=True)

        def exists(path):
            result = fs("stat " + path)
            if "File not found" in result:
                return False
            if not re.search(r"Inode:\s+\d+\s+Type:", result):
                raise ValueError(result)
            return True

        # Remove live-only state before any installed system can boot.
        for path in ("/etc/aegis/autologin", "/bin/installer",
                     "/apps/gui-installer/gui-installer", "/apps/gui-installer/app.ini",
                     "/apps/gui-installer/icon.png", "/etc/aegis/caps.d/installer",
                     "/etc/aegis/caps.d/gui-installer", "/bin/thread_test", "/bin/mmap_test",
                     "/bin/proc_test", "/bin/pty_test", "/bin/dynlink_test",
                     "/apps/gui-installer", "/usr/share/loricaos/The-Far-Shore.mp3"):
            if exists(path):
                fs(("rmdir " if path == "/apps/gui-installer" else "rm ") + path)
                if exists(path):
                    raise ValueError("cannot remove live-only path: " + path)

        # Don't stage, hash, encrypt, write and read back the live session's
        # free tail. Shrink a private, checked filesystem, not a byte range:
        # allocation bitmaps and the resize inode must remain consistent.
        # Use the shipped prefix rounded up to MiB, with at least 1 MiB
        # spare. Never relocate account data after recording its offsets.
        mib = 1024 * 1024
        blocks = min(live_blocks, ((prefix + mib - 1) // mib + 1) * (mib // BLOCK))
        if blocks < live_blocks:
            subprocess.run(["e2fsck", "-fn", image], env=env, check=True, stdout=subprocess.DEVNULL)
            subprocess.run(["resize2fs", image, str(blocks)], env=env, check=True, stdout=subprocess.DEVNULL)
            if image.stat().st_size != blocks * BLOCK:
                raise ValueError("unexpected factory filesystem size")

        def single_block(path):
            # Require exactly one direct block. Never infer offsets from
            # neighboring files or a particular factory inode numbering.
            lines = fs("blocks " + path).strip().splitlines()
            return int(lines[-1]) * BLOCK

        inodes, offsets = [], []
        for path, mode in (("/etc/passwd", "0644"), ("/etc/shadow", "0600"),
                           ("/etc/group", "0644"), ("/etc/aegis/admin", "0600")):
            fs(f"set_inode_field {path} mode 010{mode}")
            match = re.search(r"located at block (\d+), offset (0x[0-9a-fA-F]+)",
                              fs("imap " + path))
            if not match:
                raise ValueError("cannot locate " + path)
            inodes.append(int(match[1]) * BLOCK + int(match[2], 16))
            offsets.append(single_block(path))

        for path in ("/home/live", "/home/live/Pictures"):
            if not re.search(r"Type:\s+directory\b", fs("stat " + path)):
                raise ValueError("missing factory home: " + path)
            for field in ("uid", "gid"):
                fs(f"set_inode_field {path} {field} 0")
        start = single_block("/home")
        # Unlinking leaves live-only binaries and music in free blocks. Copy
        # only allocated blocks at their original offsets into a fresh image.
        factory = Path(tmp) / "factory.img"
        subprocess.run(["e2image", "-ra", image, factory], env=env, check=True)
        subprocess.run(["e2fsck", "-fn", factory], env=env, check=True, stdout=subprocess.DEVNULL)
        data = factory.read_bytes()
        if len(data) != blocks * BLOCK or struct.unpack_from("<I", data, 1028)[0] != blocks:
            raise ValueError("factory block count differs from descriptor")
        if struct.unpack_from("<H", data, 1024 + 206)[0] != 127:
            raise ValueError("rebuild rootfs with 2 TiB descriptor reserve (-E resize=536870912)")
        home = None
        pos = start
        while pos < start + BLOCK:
            ino, size, length, kind = struct.unpack_from("<IHBB", data, pos)
            if size < 8 + length or size % 4 or pos + size > start + BLOCK:
                raise ValueError("invalid /home record")
            name = data[pos + 8:pos + 8 + length]
            if ino and name not in (b".", b".."):
                if name != b"live" or kind != 2 or size < 40 or home is not None:
                    raise ValueError("expected only /home/live with room for a 31-byte name")
                home = pos
            pos += size
        if home is None:
            raise ValueError("factory home not found")

        version = b"LORINST4" if indexed else b"LORINST3"
        header = struct.pack("<8s11I", version, blocks, home, *inodes, *offsets, live_blocks)
        snapshot = esp.read_bytes() + data
        digest = hashlib.sha256(header)
        digest.update(snapshot)
        descriptor = (header + digest.digest()).ljust(512, b"\0")
        if indexed:
            first = packed_disk.pack(live)
            second = packed_disk.pack(descriptor + snapshot, live)
            if (packed_disk.unpack(first) != live or
                    packed_disk.unpack(second, live) != descriptor + snapshot):
                raise ValueError("indexed module round trip failed")
            (output.parent / "rootfs.img").write_bytes(first)
            output.write_bytes(second)
            return
        packed = zlib.compress(snapshot)
        # ramdisk1 exposes only whole sectors. The stream is self-terminating.
        if len(packed) > len(snapshot):
            raise ValueError("installation image did not compress")
        with output.open("wb") as f:
            f.write(descriptor)
            f.write(packed)
            f.write(bytes(-len(packed) % 512))


def iso(kernel, root, esp, directory):
    indexed = packed_disk.FEATURE in kernel.read_bytes()
    build(root, esp, directory / "esp.img", indexed=indexed, raw_live=directory / "rootfs.img")


if __name__ == "__main__":
    if len(sys.argv) == 6 and sys.argv[1] == "--iso":
        iso(*map(Path, sys.argv[2:]))
    elif len(sys.argv) != 4:
        sys.exit("usage: build-install-media.py ROOTFS ESP OUTPUT | --expand ROOTFS OUTPUT | "
                 "--iso KERNEL ROOTFS ESP DIRECTORY")
    elif sys.argv[1] == "--expand":
        expand(*map(Path, sys.argv[2:]))
    else:
        build(*map(Path, sys.argv[1:]))
