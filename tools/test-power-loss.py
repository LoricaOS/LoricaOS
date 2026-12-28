#!/usr/bin/env python3
"""Test an incomplete JBD transaction and a real SIGKILL during a guest copy.

    python3 tools/test-power-loss.py build/loricaos-server.iso \
        --code /usr/share/OVMF/OVMF_CODE_4M.fd --vars /usr/share/OVMF/OVMF_VARS_4M.fd

Uses Setup's experimental ext3 root on a private VirtIO disk. Requires
Python 3.11+, QEMU, e2fsck and debugfs with journal_write -c on PATH.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import time

from catalog_guest import file_bytes
from session_accounts import PASSWORDS, PRIMARY, check_boot, inject, installed_primary, installer


ROOT = 9 << 20  # GPT partition offset verified by installer.check_disk
BLOCK = 4096
HOME = f"home/{PRIMARY}/"
NOTES = HOME + "notes"
CONTROL = HOME + "control"
SOURCE = HOME + "source"
PARTIAL = HOME + "partial"
ORIGINAL = b"first page\n".ljust(BLOCK, b"a") + b"second page\n".ljust(BLOCK, b"b")
COMMITTED = b"committed\n".ljust(BLOCK, b"c")
UNCOMMITTED = b"x" * BLOCK + b"y" * BLOCK


def debug(image, command):
    return subprocess.check_output(["debugfs", "-R", command, image],
                                   env=dict(os.environ, LC_ALL="C"), text=True)


def stage_journal(work):
    """A committed control followed by a two-block transaction with no commit."""
    image = work / "root.ext2"

    def block(path, index):
        number = int(debug(image, f"bmap /{path} {index}"))
        assert number > 0, path
        return number

    control = block(CONTROL, 0)
    first, second = block(NOTES, 0), block(NOTES, 1)
    (work / "commit").write_bytes(COMMITTED)
    (work / "tail").write_bytes(UNCOMMITTED)
    # journal_open -c enables checksums. journal_write -c omits the commit.
    commands = (f"journal_open -c\njournal_write -b {control} commit\n"
                f"journal_write -c -b {first},{second} tail\njournal_close\n")
    subprocess.run(["debugfs", "-w", image], cwd=work, input=commands, text=True, check=True)

    # debugfs can exit zero on command errors. Check the actual log and home
    # bytes before publishing the fixture to the still-stopped installation.
    with image.open("rb") as src:
        src.seek(1024)
        sb = src.read(1024)
        assert sb[92] & 4 and sb[96] & 4, "expected has_journal and needs_recovery"
        # Setup allocates the first twelve journal blocks contiguously.
        journal = int(debug(image, "bmap <8> 0"))
        src.seek(journal * BLOCK)
        header, desc, data, commit, tail, a, b, end = [src.read(BLOCK) for _ in range(8)]
        magic = 0xc03b3998
        sequence, start = struct.unpack_from(">II", header, 24)
        assert start == 1 and struct.unpack_from(">IIII", desc) == (magic, 1, sequence, control)
        assert data == COMMITTED and struct.unpack_from(">III", commit) == (magic, 2, sequence)
        assert struct.unpack_from(">IIII", tail) == (magic, 1, sequence + 1, first)
        # Classic 32-bit JBD tags, with a 16-byte UUID after the first tag.
        assert struct.unpack_from(">I", tail, 36)[0] == second and a + b == UNCOMMITTED
        assert end == bytes(BLOCK), "unexpected record after incomplete transaction"
        assert file_bytes(image, CONTROL) == b"o" * BLOCK and file_bytes(image, NOTES) == ORIGINAL
        src.seek(0)
        with (work / "disk.raw").open("r+b") as disk:
            disk.seek(ROOT)
            shutil.copyfileobj(src, disk)


def login(vm, args):
    installer["sign_in"](vm, args, "vblk0", PASSWORDS[PRIMARY])
    vm.expect(f"\n{PRIMARY}@loricaos:~", 20)


def recover(work, args, label, source):
    # Only the installed guest replays the disk. Sync any subsequent login
    # writes before the host takes a fresh partition copy and runs e2fsck -fn.
    with installer["boot"](work, args, False) as vm:
        login(vm, args)
        vm.offset = vm.line("sync && echo synced")
        vm.expect("\nsynced\r", 10)
    check_boot(vm.log)
    vm.log.rename(work / (label + ".log"))
    image = installer["check_disk"](work, work / "disk.raw", 512, False, False)
    with image.open("rb") as src:
        src.seek(1024)
        sb = src.read(1024)
        assert sb[92] & 4 and not sb[96] & 4, "journal still pending or missing"
        src.seek(int(debug(image, "bmap <8> 0")) * BLOCK + 28)
        assert src.read(4) == bytes(4), "journal start was not cleared"
    assert file_bytes(image, CONTROL) == COMMITTED, "committed transaction lost"
    assert file_bytes(image, NOTES) == ORIGINAL, "pre-existing notes changed"
    assert file_bytes(image, SOURCE) == source, "pre-existing source changed"
    return image


def interrupt_copy(work, args, image, length):
    # Track the destination inode on the raw disk. Prompt echoes, unrelated
    # writes and elapsed time alone cannot trigger a power cut.
    location = debug(image, "imap /" + PARTIAL)
    match = re.search(r"located at block (\d+), offset (0x[0-9a-fA-F]+)", location)
    if not match:
        raise RuntimeError(f"Cannot locate destination inode: {location}")
    offset = ROOT + int(match[1]) * BLOCK + int(match[2], 16) + 4  # i_size_lo
    with installer["boot"](work, args, False) as vm, (work / "disk.raw").open("rb") as disk:
        login(vm, args)

        def size():
            return struct.unpack("<I", os.pread(disk.fileno(), 4, offset))[0]

        assert size() == 0, "destination was not empty"
        start = vm.line("cat source >> partial")
        deadline = time.monotonic() + 30
        previous = 0
        while time.monotonic() < deadline:
            current = size()
            if current >= length:
                raise RuntimeError("copy already finished before SIGKILL")
            if 0 < previous < current:
                vm.power_cut()
                break
            previous = current
            time.sleep(.001)
        else:
            raise RuntimeError(f"no sustained destination growth, last size {previous}")
    check_boot(vm.log)
    assert f"\n{PRIMARY}@loricaos:~".encode() not in vm.log.read_bytes()[start:], "copy exited"
    vm.log.rename(work / "interrupted.log")
    print(f"SIGKILL during guest copy: {previous} -> {current} of {length} bytes", flush=True)
    return current


def run(work, args):
    source = b"".join(f"block {i}\n".encode().ljust(BLOCK, b".") for i in range(4096))
    inject(work, {CONTROL: b"o" * BLOCK, NOTES: ORIGINAL, SOURCE: source, PARTIAL: b""})
    stage_journal(work)
    image = recover(work, args, "replay", source)
    assert file_bytes(image, PARTIAL) == b""
    print("PASS: committed control replayed, both uncommitted blocks discarded", flush=True)

    observed = interrupt_copy(work, args, image, len(source))
    image = recover(work, args, "reboot", source)
    partial = file_bytes(image, PARTIAL)
    assert partial is not None and observed <= len(partial) < len(source), "expected an interrupted copy"
    assert partial == source[:len(partial)], "damaged copy prefix"
    print(f"PASS: recovered {len(partial)} exact prefix bytes, user files intact, e2fsck clean")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("server", type=Path)
    cli.add_argument("--code", type=Path, default="/usr/share/OVMF/OVMF_CODE_4M.fd")
    cli.add_argument("--vars", type=Path, default="/usr/share/OVMF/OVMF_VARS_4M.fd")
    options = cli.parse_args()
    with installed_primary(options.server, options.code, options.vars, journal=True) as (work, args):
        run(work, args)
