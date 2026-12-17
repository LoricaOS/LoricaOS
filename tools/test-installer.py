#!/usr/bin/env python3
"""Install into a new throwaway QEMU disk, then boot it without the ISO.

Only accepts an ISO and firmware, never an existing target disk. No network
unless --network-profile adds an isolated DHCP server on installed boots.
Use --desktop for the graphical wizard, --encrypted for the unlock path,
and --lifecycle to exercise cancellation, two disks and a second sign-in.
"""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time
import zlib
from job_control import check_session, interrupt, interrupt_started
from qemu_guest import qemu


def copy_partition(src, dst, start, length):
    """Copy only allocated runs when supported. Never materialize a whole
    multi-GiB partition in memory or treat a failed read as a hole."""
    import errno
    end = start + length
    sparse = hasattr(os, "SEEK_DATA") and hasattr(os, "SEEK_HOLE")
    with dst.open("wb") as out:
        out.truncate(length)
        pos = start
        while pos < end:
            stop = end
            if sparse:
                try:
                    data = os.lseek(src.fileno(), pos, os.SEEK_DATA)
                    if data >= end:
                        break
                    stop = min(os.lseek(src.fileno(), data, os.SEEK_HOLE), end)
                    pos = data
                except OSError as exc:
                    if exc.errno == errno.ENXIO:
                        break
                    if exc.errno not in (errno.EINVAL, errno.ENOTSUP):
                        raise
                    sparse = False
            assert stop > pos
            while pos < stop:
                block = os.pread(src.fileno(), min(stop - pos, 1 << 20), pos)
                assert block, "short partition read"
                if block.count(0) != len(block):
                    out.seek(pos - start)
                    out.write(block)
                pos += len(block)


def check_disk(directory, disk, sector, encrypted, desktop):
    size = disk.stat().st_size
    with disk.open("rb") as f:
        table = None
        for lba in (1, size // sector - 1):
            f.seek(lba * sector)
            header = bytearray(f.read(92))
            assert header[:8] == b"EFI PART"
            crc, = struct.unpack_from("<I", header, 16)
            header[16:20] = bytes(4)
            assert zlib.crc32(header) == crc
            assert struct.unpack_from("<Q", header, 24)[0] == lba
            start, = struct.unpack_from("<Q", header, 72)
            f.seek(start * sector)
            entries = f.read(128 * 128)
            assert zlib.crc32(entries) == struct.unpack_from("<I", header, 88)[0]
            assert table is None or entries == table
            table = entries
        efi, last = struct.unpack_from("<QQ", entries, 32)
        start, end = struct.unpack_from("<QQ", entries, 160)
        assert efi * sector == 1 << 20 and last + 1 == start and start * sector == 9 << 20
        assert (end + 2) * sector + len(entries) == size
        assert len({bytes(header[56:72]), entries[16:32], entries[144:160]}) == 3
        f.seek(start * sector)
        assert (f.read(8) == b"LORICRY1") == encrypted
        if encrypted:
            return  # Let the actual boot-time unlock and sign-in check the contents.
        fs = directory / "root.ext2"
        length = (end + 1 - start) * sector
        copy_partition(f, fs, start * sector, length)
        if size > 16 << 30:
            with fs.open("rb") as root:
                root.seek(1028)
                blocks, = struct.unpack("<I", root.read(4))
                assert blocks == length // 4096, (blocks, length)
                print(f"installer: verified multi-block group table ({blocks} blocks)")
    subprocess.run(["e2fsck", "-fn", fs], check=True)

    def debug(command):
        return subprocess.check_output(["debugfs", "-R", command, fs], text=True,
                                       stderr=subprocess.STDOUT, env=dict(os.environ, LC_ALL="C"))

    accounts = debug("cat /etc/passwd")
    assert "river:x:0:0:river:/home/river:/bin/stsh" in accounts and "live:" not in accounts
    assert "Type: directory" in debug("stat /home/river/Pictures")
    assert "Mode:  0600" in debug("stat /etc/shadow")
    assert "Mode:  0600" in debug("stat /etc/aegis/admin")
    for path in ("/etc/aegis/autologin", "/bin/installer", "/apps/gui-installer", "/home/live",
                 "/etc/aegis/caps.d/gui-installer", "/etc/aegis/caps.d/installer"):
        assert "File not found" in debug("stat " + path), path
    assert ("Type: regular" in debug("stat /bin/lumen")) == desktop
    return fs


def boot(directory, args, live, *, network_profile=False, power=False):
    name = "live" if live else "installed"
    drive = "nvme,serial=TEST,logical_block_size=4096,physical_block_size=4096" \
        if args.nvme4k else "virtio-blk-pci"
    command = ["-drive", "if=none,id=target,file=disk.raw,format=raw",
               "-device", drive + ",drive=target"]
    if live:
        if args.lifecycle:
            # The installer lists NVMe before VirtIO. When installing to
            # VirtIO the other disk is the initial selection, not the target.
            other = "virtio-blk-pci" if args.nvme4k else "nvme,serial=KEEP"
            command += ["-drive", "if=none,id=keep,file=keep.raw,format=raw",
                        "-device", other + ",drive=keep"]
        command += ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]
    else:
        command += ["-drive", "if=pflash,unit=0,format=raw,readonly=on,file=code.fd",
                    "-drive", "if=pflash,unit=1,format=raw,file=vars.fd"]
        if network_profile:
            command += ["-netdev", "user,id=lan,restrict=on,ipv6=off",
                        "-device", "e1000,netdev=lan,id=card,mac=52:54:00:12:34:56"]
    return qemu(directory, name, command, power=power)


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").digest()


def capture(vm, args, name):
    if args.captures:
        time.sleep(.4)
        vm.command("screendump setup.ppm")
        shutil.copyfile(vm.log.parent / "setup.ppm", args.captures / (name + ".ppm"))


def review(vm, args, target):
    """Drive a fresh invocation as far as confirmation, never commit."""
    if args.desktop:
        vm.keys("ctrl-alt-i")
        vm.expect("[INSTALLER] screen=1", 10)
        vm.expect("[LUMEN] installer ready", 10)
        capture(vm, args, "welcome")
        vm.keys(":administrator", "ret")
        vm.expect("[INSTALLER] screen=2", 10)
        vm.expect("[LUMEN] installer ready", 10)
        if args.lifecycle:
            vm.keys("down")
            if args.nvme4k:
                vm.keys("up")
            capture(vm, args, "storage")
        vm.keys("ret")
        vm.expect("[INSTALLER] screen=3", 5)
        vm.keys(":river", "ret", ":testpass", "ret", ":testpass", "ret")
        vm.expect("[INSTALLER] screen=4", 5)
        if not args.encrypted:
            vm.keys("spc")
        if args.journal:
            vm.keys("tab", "spc")
        capture(vm, args, "security")
        vm.keys("ret")
        vm.expect("[INSTALLER] screen=5", 5)
        if args.lifecycle or args.journal:
            vm.expect(f"[INSTALLER] review disk={target} encrypted={int(args.encrypted)} journal={int(args.journal)}", 5)
        capture(vm, args, "review")
    else:
        vm.keys(":installer", "ret")
        vm.expect("admin password:", 10)
        vm.keys(":administrator", "ret")
        vm.expect("Disk number", 10)
        vm.keys("1", "x", "ret")
        vm.expect("Choose an available disk", 5)
        if args.lifecycle:
            vm.expect("nvme0", 5)
            vm.expect("vblk0", 5)
        vm.expect("Disk number", 5)
        vm.keys("2" if args.lifecycle and not args.nvme4k else "1", "ret",
                ":river", "ret", ":testpass", "ret", ":testpass", "ret", "ret")
        vm.expect("Encrypt the system partition?", 10)
        vm.keys("y" if args.encrypted else "n", "ret")
        vm.expect("Use an experimental ext3 journal",10)
        if args.journal:
            vm.keys("y", "ret")
        else:
            vm.keys("ret")
        vm.expect("Erase disk      " + target, 5)
        if args.lifecycle:
            vm.expect("UEFI required", 5)
            vm.expect("2 TiB", 5)
            if args.encrypted:
                vm.expect("original account password", 5)
        vm.expect("Type the exact disk name", 5)
        capture(vm, args, "review")


def install(vm, args, target, untouched):
    if args.desktop:
        if args.session:
            vm.expect("[BASTION] greeter ready", 90)
            vm.keys(":live", "tab", ":live", "ret")
        vm.expect("[DOCK] ready")
    else:
        vm.expect("login:")
        vm.keys(":live", "ret")
        vm.expect("password:")
        vm.keys(":live", "ret")
        vm.expect("~#")
    review(vm, args, target)
    if args.lifecycle:
        # Enter the *other* valid name, not just a malformed name.
        vm.keys(":vblk0" if args.nvme4k else ":nvme0", "ret")
        if args.desktop:
            vm.keys("esc", "esc", "esc", "esc", "esc")
            vm.expect("[INSTALLER] cancelled", 8)
        else:
            vm.expect("Installation cancelled. No disk was changed.", 8)
            vm.expect("~#", 5)
        for path, expected in untouched.items():
            assert digest(path) == expected, f"{path.name} modified on cancellation"
        print("installer: cancellation at final review left both disks unchanged")
        review(vm, args, target)
    if args.desktop:
        vm.keys("right", "ret")  # no name, no write
    for path, expected in untouched.items():
        assert digest(path) == expected, f"{path.name} modified before confirmation"
    vm.keys(":" + target)
    if args.desktop:
        vm.keys("ret")
        capture(vm, args, "confirm")
    # Compare Setup cost separately from boot, scripted typing and disk checks.
    start = time.monotonic()
    vm.keys("ret")
    if args.desktop:
        vm.expect("[INSTALLER] done", 300)
    else:
        vm.expect("Installation complete on " + target, 300)
    print(f"installer: final confirmation to completion {time.monotonic() - start:.2f}s")
    capture(vm, args, "complete")


def sign_in(vm, args, target, password):
    if args.encrypted:
        vm.expect("Unlock LoricaOS root:")
        vm.keys(":testpass", "ret")  # original unlock, even after login reset
        vm.expect("[CRYPT] OK: encrypted root unlocked")
    prefix="[EXT3] OK: " if args.journal else "[EXT2] OK: "
    vm.expect(prefix+"mounted " + ("cryptroot" if args.encrypted else target + "p1"))
    if args.desktop:
        vm.expect("[BASTION] greeter ready", 300)
        capture(vm, args, "installed-greeter")
        vm.keys(":river", "tab", ":" + password, "ret")
        # Decrypting the compositor, fonts and clients under TCG is slow.
        vm.expect("[LUMEN] ready", 300)
        vm.expect("[DOCK] ready", 150)
        data = vm.log.read_bytes()
        assert b"autologin OK" not in data and b"item=installer" not in data
        if args.session:
            vm.keys("ctrl-alt-l")
            vm.expect("[BASTION] lock ready", 60)
            capture(vm, args, "installed-lock")
            vm.keys(":" + password, "ret")
            vm.expect("[LUMEN] session resumed", 60)
            print("installed: locked and resumed the installed account")
    else:
        # The monitor acknowledges sendkey before the console consumes it.
        # In particular, don't queue Return while an encrypted boot under
        # TCG is still echoing the last character. Never resubmit a password.
        vm.expect("login:")
        vm.keys(":river", "ret")
        vm.expect("password:")
        started = time.monotonic()
        for char in password:
            vm.keys(":" + char)
            vm.expect("*", 10)
        print("sign-in: console acknowledged input; submitting")
        vm.keys("ret")
        # login issues this clear only after authentication and identity change.
        vm.expect("\033[2J\033[H", 60)
        print(f"sign-in: accepted in {time.monotonic()-started:.2f}s")
        vm.expect("river@", 60)
        print(f"sign-in: shell ready in {time.monotonic()-started:.2f}s")
        vm.keys(":pwd", "ret")
        vm.expect("/home/river", 30)


def settings_session(vm, args, first):
    """Switch to Light once, then verify the app and both panels on a cold boot."""
    vm.keys("esc", "alt-spc", ":settings", "ret")
    vm.expect("[SETTINGS] connected", 30)
    time.sleep(.7)
    if first:
        vm.keys("right", "right", "ret")
        vm.expect("[SETTINGS] saved page=Appearance light=1", 10)
        time.sleep(1.6)
    name = "settings-saved" if first else "settings-persisted"
    capture(vm, args, name)
    vm.command("screendump settings.ppm")
    _, dimensions, _, rgb = (vm.log.parent / "settings.ppm").read_bytes().split(b"\n", 3)
    w, h = map(int, dimensions.split())
    for x, y in ((w//2+80, 12), (w//2-175, h-67), (w//2-285, h//2)):
        i = (y*w+x)*3
        assert sum(rgb[i:i+3]) > 385, (name, x, y, rgb[i:i+3])
    vm.keys("esc")
    vm.expect("[SETTINGS] exit", 10)


def network_session(vm, args, first):
    """Check a saved adapter policy, separately from the live address.
    The only network is QEMU's restricted, local DHCP fixture."""
    auto = "[DHCP] acquired 10.0.2.15/24"
    manual = "[DHCP] static 10.0.2.23/24"
    boot_state = auto if first else manual
    until = time.monotonic()+20
    while boot_state.encode() not in vm.log.read_bytes():
        if time.monotonic() >= until:
            raise RuntimeError(f"Missing installed network state: {boot_state}")
        time.sleep(.1)
    if not first:
        assert auto.encode() not in vm.log.read_bytes(), "manual boot temporarily used DHCP"

    def toggle(up, *markers, netman=None):
        # Guest log order depends on whether the daemon or the UI polls first.
        start = vm.log.stat().st_size
        state = "up" if up else "down"
        reply = vm.command("set_link card " + ("on" if up else "off"))
        assert b"Error" not in reply and b"not found" not in reply, reply
        required = ("[DHCP] link " + state, *markers)
        if args.desktop and netman:
            required += ("[NETMAN] " + netman,)
        deadline = time.monotonic() + 15
        while True:
            output = vm.log.read_bytes()[start:]
            missing = [m for m in required if m.encode() not in output]
            if not missing:
                break
            if time.monotonic() >= deadline:
                raise RuntimeError(f"Missing installed {state} evidence: {missing}")
            time.sleep(.1)
        vm.offset = start + len(output)

    def manual_cycle():
        start = vm.log.stat().st_size
        toggle(False, "[NET] configured: 0.0.0.0/0 gw 0.0.0.0", netman="Link down")
        if args.desktop:
            capture(vm, args, "ipv4-offline")
        else:
            vm.line("ip diagnose")
            vm.expect("Link: down", 8)
            vm.line("wc -c /etc/resolv.conf")
            vm.expect("\r\n0\r\n", 8)  # LoricaOS wc omits the single input's name.
        toggle(True, manual, netman="No gateway")
        assert auto.encode() not in vm.log.read_bytes()[start:], "manual profile fell back to DHCP"
        print("network: manual profile withdrawn and restored without DHCP: PASS")

    if args.desktop:
        vm.keys("esc", "alt-spc", ":netman", "ret")
        vm.expect("[NETMAN] connected", 12)
        vm.keys("i")
        vm.expect("[IPCONFIG] loaded mode=" + ("0" if first else "1"), 12)
        vm.expect("[IPCONFIG] ready adapter=1", 5)
        capture(vm, args, "ipv4-auto" if first else "ipv4-persisted")
        if first:
            vm.keys("m", ":10", "dot", "0", "dot", "2", "dot", ":23",
                    "tab", "tab", "tab", ":10", "dot", "0", "dot", "2", "dot", "3")
            capture(vm, args, "ipv4-manual")
            vm.keys("ret")
            capture(vm, args, "ipv4-review")
            vm.keys("esc", "ctrl-s", ":testpass", "ret")
            vm.expect("[IPCONFIG] saved mode=1", 15)
            vm.expect(manual, 10)
            time.sleep(1.1)
        vm.keys("esc")
        if not first and args.network_link:
            manual_cycle()
        capture(vm, args, "ipv4-applied" if first else "ipv4-reopened")
        vm.keys("esc")
        vm.expect("[NETMAN] exit", 10)
    else:
        def change(cmd, expected):
            vm.line("netprofile " + cmd)
            vm.expect("admin password:", 10)
            vm.keys(":testpass", "ret")
            vm.expect("Saved.", 10)
            vm.expect(expected, 15)

        vm.line("netprofile")
        vm.expect("eth0: Automatic (DHCP)" if first else "eth0: Manual", 6)
        if first:
            change("manual 10.0.2.23 24 - 10.0.2.3", manual)
        elif args.network_link:
            manual_cycle()
        vm.line("ip diagnose")
        vm.expect("DNS: 10.0.2.3 (on-link)", 8)
        vm.line("ip route")
        vm.expect("10.0.2.0/24 dev eth0 scope link src 10.0.2.23", 6)
        if not first:
            change("off", "[DHCP] disabled")
            if args.network_link:
                start = vm.log.stat().st_size
                toggle(False)
                toggle(True)
                vm.line("ip link")
                vm.expect("state UP", 6)
                assert b"[DHCP] acquired" not in vm.log.read_bytes()[start:]
            vm.line("ip diagnose")
            vm.expect("eth0: no IPv4 address configured.", 8)
            change("dhcp", auto)
    print("network: " + ("manual IPv4 and DNS saved" if first else "cold boot restored manual IPv4") +
          " PASS")


def document_checkpoint(vm, directory, disk, sector, name, expected):
    """Check a separate partition copy, never the disk attached to QEMU."""
    from catalog_guest import file_bytes
    vm.command("stop")
    try:
        assert b"paused" in vm.command("info status")
        fs = check_disk(directory, disk, sector, False, True)
        for path, content in expected.items():
            assert file_bytes(fs, "home/river/" + path) == content, (name, path)
    finally:
        vm.command("cont")
    print(f"documents: {name} forced filesystem and exact bytes: PASS")


def first_session(vm, args, checkpoint=None):
    if args.desktop:
        time.sleep(.5)
        if args.settings:
            settings_session(vm, args, True)
        if args.documents:
            from document_guest import create
            create(vm, "river", lambda name: capture(vm, args, name))
        vm.keys("esc", "alt-spc", ":editor", "ret")
        vm.expect("[EDIT] connected", 60)
        time.sleep(.5)
        vm.keys(":riverdocument", "ctrl-s")
        vm.expect("[EDIT] saved /home/river/untitled.txt", 30)
        vm.keys("esc")
        vm.expect("[EDIT] exit", 5)
        vm.keys("ctrl-alt-t")
        time.sleep(4 if args.encrypted else .7)
    else:
        vm.line("echo riverdocument > untitled.txt")
        vm.expect("untitled.txt", 30)
        vm.expect("~#", 30)
    # Only an exit status of zero from the real password change starts
    # the foreground witness in the graphical PTY (no serial echo).
    start = vm.line("adminpw --login river" + (" && sleep 30" if args.desktop else ""))
    for prompt, value in (("admin password:", "testpass"), ("New login password:", "newpass"),
                          ("Confirm new login password:", "newpass")):
        if args.desktop:
            time.sleep(5 if args.encrypted else .7)
        else:
            vm.expect(prompt, 60)
        vm.keys(":" + value, "ret")
    if args.desktop:
        interrupt_started(vm, start, settle=5 if args.encrypted else 1)
    else:
        vm.expect("Login password changed.", 60)
        vm.expect("~#", 5)
    if checkpoint:
        # Replace an existing inode, then remove the new one. A successful
        # rename alone is not evidence the displaced inode was reclaimed.
        interrupt(vm, "replace", "echo old > old && echo new > new && mv new old && sync && sleep 30",
                  console=not args.desktop)
        checkpoint("replacement", {"old": b"new\n", "new": None})
        interrupt(vm, "delete", "rm old && sync && sleep 30", console=not args.desktop)
        checkpoint("unlink", {"old": None, "new": None})
    interrupt(vm, "saved", "sync && sleep 30", settle=5 if args.encrypted else .65,
              console=not args.desktop)


def second_session(vm, args):
    if args.desktop:
        time.sleep(.5)
        if args.settings:
            settings_session(vm, args, False)
        if args.documents:
            from document_guest import reopen
            reopen(vm, "river", lambda name: capture(vm, args, name))
        vm.keys("esc", "ctrl-alt-t")
        time.sleep(4 if args.encrypted else .7)
    settle = 5 if args.encrypted else .65
    # Leave room for the substitution's interpreter and cat on encrypted media.
    interrupt(vm, "document", "test $(cat untitled.txt) = riverdocument && sleep 30",
              settle=18 if args.encrypted else settle, console=not args.desktop)
    # Check that the guest test command can see a known file first.
    interrupt(vm, "installed", "test -e /bin/stsh && sleep 30", settle=settle,
              console=not args.desktop)
    for path in ("/bin/installer", "/etc/aegis/autologin", "/apps/gui-installer", "/home/live"):
        interrupt(vm, "installed", f"test -e {path} || sleep 30", settle=settle,
                  console=not args.desktop)
    if args.desktop:
        vm.keys("ctrl-alt-t")
        time.sleep(.4)


def journal_fixture(directory, args, stage):
    """Operate only on this test's stopped, disposable installation. Stage
    an independent native transaction or verify its exact home bytes."""
    disk = directory / "disk.raw"
    image = directory / "journal.ext3"
    start = 9 << 20
    key = None
    if args.encrypted:
        from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
        with disk.open("rb") as f:
            f.seek(start)
            header = f.read(4096)
        assert header[:8] == b"LORICRY1"
        key = hashlib.pbkdf2_hmac("sha256", b"testpass", header[20:36], 100000, 64)
        start += 4096

    def transfer(src, dst, count, encrypt):
        if not key:
            for _ in range(count // 8):
                dst.write(src.read(4096))
            return
        aes = algorithms.AES(key)
        for sector in range(count):
            cipher = Cipher(aes, modes.XTS(sector.to_bytes(16, "little")))
            ctx = cipher.encryptor() if encrypt else cipher.decryptor()
            dst.write(ctx.update(src.read(512)) + ctx.finalize())

    size = disk.stat().st_size
    sector = 4096 if args.nvme4k else 512
    length = ((size - 16384 - sector - start) // 4096) * 8
    with disk.open("rb") as src, image.open("wb") as dst:
        src.seek(start)
        transfer(src, dst, length, False)
    with image.open("rb") as f:
        f.seek(1024)
        sb = f.read(1024)
        assert sb[120:135] == b"lorica-journal\0" and sb[92] & 4 and not sb[96] & 4
    subprocess.run(["e2fsck", "-fn", image], check=True)
    if not stage:
        assert subprocess.check_output(["debugfs", "-R", "cat /replayed", image]) == b"new"
        print("installer: journal replay and independent offline check PASS")
        return
    (directory / "old").write_bytes(b"old")
    (directory / "new").write_bytes(b"new".ljust(4096, b"\0"))

    def edit(commands):
        subprocess.run(["debugfs", "-w", image], cwd=directory, input=commands.encode(), check=True)

    edit("write old /replayed\n")
    block = int(subprocess.check_output(["debugfs", "-R", "bmap /replayed 0", image]))
    edit(f"journal_open -c\njournal_write -b {block} new\njournal_close\n")
    with image.open("rb") as src, disk.open("r+b") as dst:
        src.seek(1120)
        assert src.read(1)[0] & 4
        src.seek(block * 4096)
        assert src.read(3) == b"old"
        src.seek(0)
        dst.seek(start)
        transfer(src, dst, length, True)


def offline_recovery(directory, args):
    with boot(directory, args, False) as vm:
        # Installed server menu: normal, previous, offline recovery.
        time.sleep(3)
        vm.keys("down", "down", "ret")
        try:
            vm.expect("LoricaOS Offline Recovery", 25)
            if args.encrypted:
                vm.expect("Root passphrase:", 10)
                vm.keys(":testpass", "ret")
            vm.expect("Replay the installed ext3 journal?", 40)
            vm.keys("y", "ret")
            vm.expect("Journal replay complete.", 30)
            vm.expect("is clean (", 60)
            capture(vm, args, "recovered")
        finally:
            if args.captures:
                shutil.copyfile(vm.log, args.captures / "offline.log")


def run(args, directory):
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    disk = directory / "disk.raw"
    with disk.open("xb") as f:
        f.truncate((17 << 30) if args.large_disk else (192 << 20))
    untouched = {disk: digest(disk)}
    if args.lifecycle:
        other = directory / "keep.raw"
        with other.open("xb") as f:
            for i in range(160):
                f.write(bytes([i + 1]) * (1 << 20))
        untouched[other] = digest(other)
    (directory / "code.fd").write_bytes(args.code.read_bytes())
    (directory / "vars.fd").write_bytes(args.vars.read_bytes())
    target = "nvme0" if args.nvme4k else "vblk0"
    with boot(directory, args, True) as vm:
        install(vm, args, target, untouched)
    if args.lifecycle:
        assert digest(other) == untouched[other], "non-target disk changed"
        print(f"installer: {target} selected, non-target disk intact")
    sector = 4096 if args.nvme4k else 512
    fs=check_disk(directory, disk, sector, args.encrypted, args.desktop)
    if fs:
        with fs.open('rb') as f:
            f.seek(1024+92)
            assert bool(f.read(1)[0]&4)==args.journal
        if args.journal:
            print("installer: verified internal journal on installed filesystem")
    if args.replay:
        journal_fixture(directory, args, True)
        if args.replay == "offline":
            offline_recovery(directory, args)
            journal_fixture(directory, args, False)
    for attempt in range(1,args.signin_boots+1):
        with boot(directory, args, False, network_profile=args.network_profile) as vm:
            try:
                sign_in(vm, args, target, "testpass")
                if args.network_profile:
                    network_session(vm, args, attempt==1)
                if args.lifecycle:
                    def checkpoint(name, expected):
                        document_checkpoint(vm, directory, disk, sector, name, expected)
                    first_session(vm, args, checkpoint if args.documents else None)
                elif args.jobs:
                    check_session(vm, args.desktop, "river")
                if args.replay=="boot" and not args.lifecycle:
                    # A subsequent login write may leave a different, already
                    # checkpointed transaction pending until explicit sync.
                    if args.desktop:
                        vm.keys("esc","ctrl-alt-t")
                        time.sleep(4 if args.encrypted else .7)
                    interrupt(vm, "replay sync", "sync && sleep 30",
                              settle=5 if args.encrypted else .65, console=not args.desktop)
                print(f"sign-in: disk-only boot {attempt}/{args.signin_boots} PASS")
            finally:
                if args.captures:
                    shutil.copyfile(vm.log, args.captures / f"installed-{attempt}.log")
        if args.network_profile and attempt==1:
            from catalog_guest import file_bytes
            saved = check_disk(directory, disk, sector, False, args.desktop)
            assert file_bytes(saved, "etc/aegis/network-525400123456.conf") == (
                b"LNP1\x01\x0a\x00\x02\x17\xff\xff\xff\x00" + bytes(4) + b"\x0a\x00\x02\x03")
            assert file_bytes(saved, "etc/resolv.conf") == b"nameserver 10.0.2.3\n"
            print("network: stopped-disk profile and DNS bytes PASS")
    print("installer: PASS (installation, disk-only UEFI boot and new account sign-in)")
    if args.replay == "boot":
        journal_fixture(directory, args, False)
    if args.lifecycle:
        with boot(directory, args, False) as vm:
            sign_in(vm, args, target, "newpass")
            second_session(vm, args)
            if args.jobs:
                check_session(vm, args.desktop, "river")
        fs = check_disk(directory, disk, sector, args.encrypted, args.desktop)
        if fs:
            from catalog_guest import file_bytes
            assert file_bytes(fs, "home/river/untitled.txt") == (
                b"riverdocument" if args.desktop else b"riverdocument\n")
            if args.settings:
                prefs = file_bytes(fs, "home/river/.config/aegis/theme.conf")
                assert b"light=on\n" in prefs and b"glass=1\n" in prefs
                print("settings: PASS (installed account, panels and cold boot)")
            if args.documents:
                root = "home/river/journal/"
                assert file_bytes(fs, root+"notes.txt") == b"morning\ncoffee\n"
                assert file_bytes(fs, root+"review.txt") == b"revised\n"
                assert file_bytes(fs, root+"archive/review.txt") == b"revised\n"
                assert file_bytes(fs, root+"draft.txt") is None
                assert file_bytes(fs, "home/river/old") is None
                assert file_bytes(fs, "home/river/new") is None
                print("documents: original and revision match exact bytes after reboot")
        print("lifecycle: PASS (second disk-only sign-in, changed login, saved document, live files absent)")
    if args.catalog_desktop:
        from catalog_guest import test_catalog
        test_catalog(directory, args, boot, check_disk)


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O: installer assertions are required")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--desktop", action="store_true")
    parser.add_argument("--session", action="store_true",
                        help="sign in on non-autologin preview media and exercise installed lock/unlock")
    parser.add_argument("--documents", action="store_true",
                        help="also verify Pass 07 document bytes after the second boot")
    parser.add_argument("--settings", action="store_true",
                        help="change a dark preview to Light and verify it after the second boot")
    parser.add_argument("--encrypted", action="store_true")
    parser.add_argument("--journal", action="store_true",
                        help="opt in to the experimental ext3 system volume")
    parser.add_argument("--replay", choices=("boot","offline"),
                        help="stage a pending journal in the stopped test installation")
    parser.add_argument("--signin-boots", type=int, default=1, metavar="N",
                        help="require N consecutive disk-only sign-ins on the same installation")
    parser.add_argument("--network-profile", action="store_true",
                        help="save IPv4/DNS on a restricted QEMU LAN, verify a second cold boot")
    parser.add_argument("--network-link", action="store_true",
                        help="also cycle carrier after reboot in Manual and (server) Off modes")
    parser.add_argument("--nvme4k", action="store_true")
    parser.add_argument("--large-disk", action="store_true",
                        help="install on a new sparse 17 GiB disk and verify growth past 16 GiB")
    parser.add_argument("--jobs", action="store_true", help="check job control in the installed session")
    parser.add_argument("--lifecycle", action="store_true",
                        help="also cancel, check a second disk, change login and verify a saved file after reboot")
    parser.add_argument("--captures", type=Path, help="retain Setup screenshots")
    parser.add_argument("--catalog-desktop", type=Path, metavar="DESKTOP_ISO",
                        help="exercise offline Herald staging on a catalog-test server ISO")
    parser.add_argument("--expect-kernel-change", action="store_true",
                        help="require the catalog update to refuse a different kernel and roll back")
    parser.add_argument("--code", type=Path, default="/usr/share/OVMF/OVMF_CODE_4M.fd")
    parser.add_argument("--vars", type=Path, default="/usr/share/OVMF/OVMF_VARS_4M.fd")
    options = parser.parse_args()
    if options.network_link and not options.network_profile:
        parser.error("--network-link requires --network-profile")
    if options.network_profile:
        if (options.encrypted or options.replay or options.lifecycle or options.catalog_desktop
                or options.jobs or options.signin_boots!=1):
            parser.error("--network-profile requires a standalone plaintext installation")
        options.signin_boots = 2
    if options.signin_boots<1 or (options.signin_boots>1 and
                                 (options.lifecycle or options.jobs or options.catalog_desktop)):
        parser.error("--signin-boots needs a positive count; repeats require a sign-in-only run")
    if options.replay and (not options.journal or options.large_disk or
                           (options.replay=="offline" and options.desktop)):
        parser.error("--replay needs --journal, normal-size disk, and server for offline recovery")
    if options.large_disk and (options.encrypted or options.catalog_desktop):
        parser.error("--large-disk requires plaintext offline inspection without catalog staging")
    if options.settings and (not options.desktop or not options.lifecycle or options.encrypted):
        parser.error("--settings needs --desktop --lifecycle and plaintext offline inspection")
    if options.documents and (not options.desktop or not options.lifecycle or options.encrypted):
        parser.error("--documents needs --desktop --lifecycle and plaintext offline inspection")
    if options.session and not options.desktop:
        parser.error("--session requires --desktop")
    if not all(p.is_file() for p in (options.iso, options.code, options.vars)):
        parser.error("expected a live ISO and regular UEFI --code and --vars files")
    if options.expect_kernel_change and not options.catalog_desktop:
        parser.error("--expect-kernel-change requires --catalog-desktop")
    if options.catalog_desktop and (options.desktop or options.encrypted or options.lifecycle
                                    or not options.catalog_desktop.is_file()):
        parser.error("--catalog-desktop requires a desktop ISO and plaintext server setup")
    with tempfile.TemporaryDirectory() as tmp:
        run(options, Path(tmp))
