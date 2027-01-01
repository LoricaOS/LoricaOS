#!/usr/bin/env python3
"""Install into a new throwaway QEMU disk, then boot it without the ISO.

Only accepts an ISO and firmware, never an existing target disk. No network
unless --network-profile adds an isolated DHCP server on installed boots.
Use --desktop for the graphical wizard, --encrypted for the unlock path,
and --lifecycle to exercise cancellation, two disks and a second sign-in.
"""
import argparse
import hashlib
import hmac
import json
import math
import os
from pathlib import Path
import re
import runpy
import shutil
from statistics import median
import struct
import subprocess
import tempfile
import time
import wave
import zlib
from job_control import check_session, interrupt, interrupt_started
from qemu_guest import qemu


CRYPTROOT_HEADER_SIZE = 4096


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


def cryptroot_key(src):
    """Consume the LORICRY1 header written by libinstall/copy.c."""
    header = src.read(CRYPTROOT_HEADER_SIZE)
    assert len(header) == CRYPTROOT_HEADER_SIZE, "truncated cryptroot header"
    magic, version, sectors, rounds, salt, verifier = struct.unpack_from("<8sIII16s32s", header)
    assert (magic, version, sectors, rounds) == (b"LORICRY1", 1, 8, 100000), \
        "unexpected cryptroot header"
    # Changing the login password does not change the original unlock password.
    key = hashlib.pbkdf2_hmac("sha256", b"testpass", salt, rounds, 64)
    expected = hmac.digest(key, b"LoricaOS encrypted root", "sha256")
    assert hmac.compare_digest(verifier, expected), "cryptroot test passphrase verification failed"
    return key


def transfer_cryptroot(src, dst, length, key, *, encrypt=False):
    """XTS numbers 512-byte sectors from zero after the header, even on 4Kn."""
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    assert length > 0 and length % 512 == 0, "invalid cryptroot payload length"
    aes = algorithms.AES(key)
    for sector in range(length // 512):
        data = src.read(512)
        assert len(data) == 512, f"short cryptroot read at sector {sector}"
        cipher = Cipher(aes, modes.XTS(sector.to_bytes(16, "little")))
        ctx = cipher.encryptor() if encrypt else cipher.decryptor()
        dst.write(ctx.update(data) + ctx.finalize())


def check_disk(directory, disk, sector, encrypted, desktop, *, decrypt=False):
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
        # The verified ESP carries the matching BIOS stages on unsigned
        # indexed media. Compare both installed copies independently of
        # which firmware this particular test is about to use.
        f.seek(0)
        mbr = f.read(512)
        assert mbr[450] == 0xee and mbr[510:] == b"\x55\xaa"
        f.seek(1 << 20)
        esp = f.read(130 * 512)
        if sector == 512 and esp[952:960] == b"LORBIOS1":
            assert struct.unpack_from("<H", esp, 14)[0] == 130
            assert struct.unpack_from("<II", esp, 960) == (64,128)
            assert entries[256:272] == b"Hah!IdontNeedEFI"
            assert struct.unpack_from("<QQ", entries, 288) == (64, 2047)
            assert len({bytes(header[56:72]), entries[16:32], entries[144:160],
                        entries[272:288]}) == 4
            assert any(mbr[:440]) and mbr[:440] == esp[512:952]
            f.seek(64 * 512)
            assert any(esp[1024:]) and f.read(65536) == esp[1024:]
        else:
            assert not any(entries[256:384]) and not any(mbr[:440])
        f.seek(start * sector)
        assert (f.read(8) == b"LORICRY1") == encrypted
        if encrypted and not decrypt:
            return  # Layout only before the first encrypted boot.
        fs = directory / "root.ext2"
        length = (end + 1 - start) * sector
        if encrypted:
            f.seek(start * sector)
            key = cryptroot_key(f)
            with fs.open("wb") as out:
                transfer_cryptroot(f, out, length - CRYPTROOT_HEADER_SIZE, key)
        else:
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
                 "/usr/share/loricaos/The-Far-Shore.mp3",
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
    if (live and getattr(args, "audio", False)) or getattr(args, "startup_chime", False):
        wav = "installer.wav" if live else "installed.wav"
        command += ["-audiodev", f"wav,id=out,path={wav},out.frequency=48000",
                    "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=out"]
    if live:
        if args.lifecycle:
            # The installer lists NVMe before VirtIO. When installing to
            # VirtIO the other disk is the initial selection, not the target.
            other = "virtio-blk-pci" if args.nvme4k else "nvme,serial=KEEP"
            command += ["-drive", "if=none,id=keep,file=keep.raw,format=raw",
                        "-device", other + ",drive=keep"]
        command += ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]
    uefi = getattr(args, "live_uefi", False) if live else not getattr(args, "bios", False)
    if uefi:
        # Keep installed boots independent of any boot entries created by the ISO.
        variables = "live-vars.fd" if live else "vars.fd"
        if live:
            shutil.copyfile(directory / "vars.fd", directory / variables)
            print("installer: booting live ISO under OVMF UEFI")
        command += ["-drive", "if=pflash,unit=0,format=raw,readonly=on,file=code.fd",
                    "-drive", f"if=pflash,unit=1,format=raw,file={variables}"]
    if not live and network_profile:
        command += ["-netdev", "user,id=lan,restrict=on,ipv6=off",
                    "-device", "e1000,netdev=lan,id=card,mac=52:54:00:12:34:56"]
    return qemu(directory, name, command, power=power, cpus=getattr(args, "cpus", 2),
                accel=getattr(args, "accel", None))


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").digest()


def capture(vm, args, name, delay=.4):
    if args.captures:
        time.sleep(delay)
        frame = vm.log.parent / "setup.ppm"
        frame.unlink(missing_ok=True)
        vm.command("screendump setup.ppm")
        shutil.copyfile(frame, args.captures / (name + ".ppm"))


def active_frames(stream):
    """Count new PCM and leave any partly written stereo frame for the next read."""
    data = stream.read()
    trailing = len(data) % 4
    if trailing:
        stream.seek(-trailing, 1)
        data = data[:-trailing]
    return sum(abs(left) > 64 or abs(right) > 64
               for left, right in struct.iter_unpack("<hh", data))


def check_audio(vm, stage, playing=True):
    """Sample only new PCM. Pausing HDA can stop WAV growth or write silence."""
    path = vm.log.parent / "installer.wav"
    start = max(44, (path.stat().st_size + 3) // 4 * 4)
    deadline = time.monotonic() + (6 if playing else .8)
    active = 0
    with path.open("rb") as f:
        f.seek(start)
        while time.monotonic() < deadline:
            time.sleep(.1)
            active += active_frames(f)
            if active >= 4800:  # 100 ms of non-silent stereo frames
                break
    assert (active >= 4800 if playing else active == 0), (stage, active)
    print(f"installer: {stage} HDA output ({active} non-silent frames) PASS")


def save_audio(path, captures, name="installer.wav", skip=0):
    # Some QEMU versions leave the WAV sizes at zero after monitor quit.
    raw = path.read_bytes()
    assert len(raw) >= 44 and raw[:4] == b"RIFF" and raw[8:16] == b"WAVEfmt " \
        and raw[36:40] == b"data", f"missing or invalid QEMU WAV header: {path.name}"
    assert struct.unpack_from("<HHIIHH", raw, 20) == (1, 2, 48000, 192000, 4, 16), \
        "expected 48 kHz stereo PCM16"
    # Live captures can end mid-write. Only consume complete stereo frames.
    assert 0 <= skip <= len(raw)-44 and not skip % 4, "invalid audio split"
    pcm = raw[44 + skip:len(raw) - len(raw) % 4]
    if captures:
        with wave.open(str(captures / name), "wb") as out:
            out.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
            out.writeframes(pcm)
    return pcm


CHIME_QUEUED = b"[BASTION] startup chime queued"
PCM_SECOND = 48000 * 4  # bytes of 16-bit stereo


def verify_startup_chime(pcm, log, automatic):
    """Distinguish Alpenglow from a beep, the old track, a replay or silence."""
    reveal = b"[LUMEN] ready" if automatic else b"[BASTION] greeter ready"
    assert log.count(CHIME_QUEUED) == 1, "expected exactly one startup chime"
    assert 0 <= log.find(reveal) < log.find(CHIME_QUEUED), "missing first frame before chime"
    start = next((i for i, (left, right) in enumerate(struct.iter_unpack("<hh", pcm))
                  if abs(left) > 64 or abs(right) > 64), None)
    assert start is not None, "silent startup"
    pcm = memoryview(pcm)[4 * start:]
    assert len(pcm) >= 3.8 * PCM_SECOND, "truncated startup"
    # The opening has correlated but distinct channels. Reject a lost or
    # duplicated channel even if the overall level still follows the theme.
    energy = difference = 0
    for left, right in struct.iter_unpack("<hh", pcm[:PCM_SECOND]):
        energy += left*left + right*right
        difference += (left-right)**2
    assert .05 * energy < difference < .45 * energy, "unexpected startup stereo balance"
    # Relative stereo RMS at 250 ms intervals after onset, measured from
    # Glyph's 48 kHz decode of Alpenglow 01. Allow short TCG dropouts.
    reference = (100, 74, 53, 77, 75, 71, 38, 36, 28, 20, 13, 7, 4, 2, 1, 0)
    rms = []
    quarter = PCM_SECOND // 4
    for i in range(len(reference)):
        block = pcm[i*quarter:(i+1)*quarter]
        rms.append(math.sqrt(sum(x*x for x, in struct.iter_unpack("<h", block)) / (len(block)//2)))
    peak = max(rms)
    assert 500 <= peak <= 8000, f"unexpected startup level {peak:.0f}"
    levels = [round(100 * x / peak) for x in rms]
    error = sum((a-b)**2 for a, b in zip(levels, reference)) / len(reference)
    assert error < 100, f"unexpected startup envelope {levels}"
    assert not any(abs(s) > 64 for s, in struct.iter_unpack("<h", pcm[4*PCM_SECOND:])), \
        "unexpected audio after startup"
    return levels


def wait_for_startup(vm, args, stage="live"):
    """Separate the boot and Setup clips. Only --startup-chime requires a cue."""
    live = stage == "live"
    path = vm.log.parent / ("installer.wav" if live else "installed.wav")
    verify = getattr(args, "startup_chime", False)
    deadline = time.monotonic() + 15
    if verify:
        while CHIME_QUEUED not in vm.log.read_bytes() and time.monotonic() < deadline:
            time.sleep(.1)
        assert CHIME_QUEUED in vm.log.read_bytes(), f"{stage}: startup playback never completed"
    # The last write can leave up to 512 KiB in the HDA ring. Observe
    # silence in the recording before launching Setup, even for --audio
    # alone, or its welcome/mute checks could sample the startup sound.
    quiet = time.monotonic()
    with path.open("rb") as stream:
        stream.seek(44)
        while time.monotonic() - quiet < 1:
            assert time.monotonic() < deadline, f"{stage}: startup audio did not drain"
            time.sleep(.1)
            if active_frames(stream):
                quiet = time.monotonic()
        if not verify:
            return stream.tell() - 44
    pcm = save_audio(path, args.captures, f"startup-{stage}.wav")
    log = vm.log.read_bytes()
    automatic = live and not args.session
    if automatic:
        assert b"[BASTION] autologin OK for live" in log
    levels = verify_startup_chime(pcm, log, automatic)
    print(f"startup: {stage} one Alpenglow chime via HDA, relative RMS {levels} PASS")
    return len(pcm)


def check_sunrise(vm, captures):
    steps = [int(n) for n in re.findall(rb"\[INSTALLER\] sunrise=(\d+)", vm.log.read_bytes())]
    assert len(set(steps)) >= 3 and steps == sorted(steps), steps
    assert steps[0] == 0 and steps[-2] < steps[-1] == 100, steps
    if captures:
        # Sample unobstructed sky above the title, away from the cursor and music control.
        levels = []
        for stage in ("welcome", "progress-1", "progress-2", "progress-3", "complete"):
            _, size, _, rgb = (captures / (stage + ".ppm")).read_bytes().split(b"\n", 3)
            w, h = map(int, size.split())
            i = ((h//5)*w + w//2)*3
            levels.append(sum(rgb[i:i+3]))
        assert levels == sorted(levels) and levels[-1] > levels[0] + 90, levels
        print(f"installer: sunrise sky brightness {levels} PASS")


def review(vm, args, target):
    """Drive a fresh invocation as far as confirmation, never commit."""
    journal = getattr(args, "journal", False)
    if args.desktop:
        launch = vm.log.stat().st_size
        vm.keys("ctrl-alt-i")
        vm.expect("[INSTALLER] screen=1", 10)
        vm.expect("[LUMEN] installer ready", 10)
        assert b"admin password:" not in vm.log.read_bytes()[launch:]
        capture(vm, args, "welcome")
        if getattr(args, "audio", False):
            check_audio(vm, "welcome")
            vm.keys("m")
            capture(vm, args, "muted")
            time.sleep(1.6)  # Setup limits queued audio to its initial 128 KiB prebuffer.
            check_audio(vm, "muted", False)
            vm.keys("m")
            check_audio(vm, "resumed")
        vm.keys("ret")
        vm.expect("[INSTALLER] screen=2", 10)
        if args.lifecycle:
            vm.keys("down")
            if args.nvme4k:
                vm.keys("up")
        capture(vm, args, "storage")
        vm.keys("ret")
        vm.expect("[INSTALLER] screen=3", 5)
        capture(vm, args, "account")
        vm.keys(":river", "ret", ":testpass", "ret", ":testpass", "ret")
        vm.expect("[INSTALLER] screen=4", 5)
        if not args.encrypted:
            vm.keys("spc")
        if journal:
            vm.keys("tab", "spc")
        capture(vm, args, "security")
        vm.keys("ret")
        vm.expect("[INSTALLER] screen=5", 5)
        vm.expect(f"[INSTALLER] review disk={target} encrypted={int(args.encrypted)} journal={int(journal)}", 5)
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
        if journal:
            vm.keys("y", "ret")
        else:
            vm.keys("ret")
        vm.expect("Erase disk      " + target, 5)
        if args.lifecycle:
            vm.expect("UEFI ", 5)
            vm.expect("2 TiB", 5)
            if args.encrypted:
                vm.expect("original account password", 5)
        vm.expect("Type the exact disk name", 5)
        capture(vm, args, "review")


def install(vm, args, target, untouched):
    startup_bytes = 0
    if args.desktop:
        if args.session:
            vm.expect("[BASTION] greeter ready", 90)
            vm.keys(":live", "tab", ":live", "ret")
        vm.expect("[DOCK] ready")
        if args.captures:
            vm.command("mouse_move 400 120")  # Keep the pointer clear of the wizard.
            capture(vm, args, "live")
        if args.lifecycle:
            vm.keys("ctrl-alt-t")
            time.sleep(1)
            # Check for an explicit refusal, not a missing program or a prompt.
            vm.line("adminpw")
            capture(vm, args, "live-adminpw")
            interrupt(vm, "live administrator", "test $? = 1 && sleep 30")
            vm.line("exit")
            time.sleep(.5)
            print("installer: live administrator change refused")
    else:
        vm.expect("login:")
        vm.keys(":live", "ret")
        vm.expect("password:")
        vm.keys(":live", "ret")
        vm.expect("~#")
    if getattr(args, "startup_chime", False) or getattr(args, "audio", False):
        startup_bytes = wait_for_startup(vm, args)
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
        if getattr(args, "audio", False):
            check_audio(vm, "confirmation")
    # Compare Setup cost separately from boot, scripted typing and disk checks.
    start = time.monotonic()
    vm.keys("ret")
    if args.desktop:
        if args.captures:
            vm.expect("[INSTALLER] step=Checking media", 30)
            capture(vm, args, "progress-1", .1)
            step = "Encrypting" if args.encrypted else "Copying"
            vm.expect("[INSTALLER] step=" + step + " and verifying system files", 300)
            capture(vm, args, "progress-2", 1 if args.encrypted else .2)
            vm.expect("[INSTALLER] step=Installing and verifying UEFI boot files", 300)
            capture(vm, args, "progress-3", .04)
        vm.expect("[INSTALLER] done", 300)
    else:
        vm.expect("Installation complete on " + target, 300)
    print(f"installer: final confirmation to completion {time.monotonic() - start:.2f}s")
    capture(vm, args, "complete")
    if args.desktop:
        check_sunrise(vm, args.captures)
        # Enter on success must close the wizard, never restart the machine.
        time.sleep(.5)
        vm.offset = vm.log.stat().st_size
        vm.keys("ret")
        vm.expect("[LUMEN] reaped pid=", 10)
        capture(vm, args, "closed")
        if getattr(args, "audio", False):
            time.sleep(1.6)
            check_audio(vm, "closed", False)
    return startup_bytes


def check_boot_sunrise(captures, encrypted):
    """Sample the landscape itself, away from the clock, form and pointer."""
    def sample(name, x, y):
        data = (captures / (name + ".ppm")).read_bytes()
        fmt, size, scale, rgb = data.split(b"\n", 3)
        w, h = map(int, size.split())
        assert fmt == b"P6" and scale == b"255" and len(rgb) == w*h*3
        i = (y*h//100*w + x*w//100)*3
        return sum(rgb[i:i+3])

    disc = sample("boot-mountains", 69, 49)
    assert disc > 675 and sample("boot-mountains", 15, 15) < 210, "missing sunrise"
    if encrypted:
        assert sample("boot-unlock", 69, 49) < disc-90, "sun did not rise after unlock"
    first = sample("boot-reveal", 80, 27)
    lit = sample("installed-greeter", 80, 27)
    assert lit > first+35, f"static greeter sky ({first} to {lit})"
    print(f"boot: sun {disc}, greeter sky {first} to {lit} PASS")


def sign_in(vm, args, target, password, *, mark=None):
    sunrise = getattr(args, "boot_sunrise", False)
    old_interval = vm.poll_interval
    if sunrise:
        vm.poll_interval = .005
    if args.encrypted:
        vm.expect("Unlock LoricaOS root:")
        if sunrise:
            capture(vm, args, "boot-unlock", delay=0)
        vm.keys(":testpass")  # original unlock, even after login reset
        if mark:
            mark("unlock_submit")
        vm.keys("ret")
        vm.expect("[CRYPT] OK: encrypted root unlocked")
    prefix="[EXT3] OK: " if args.journal else "[EXT2] OK: "
    vm.expect(prefix+"mounted " + ("cryptroot" if args.encrypted else target + "p1"))
    if args.desktop:
        if sunrise:
            vm.expect("ms vigil-enter")
            capture(vm, args, "boot-mountains", delay=0)
        vm.expect("[BASTION] greeter ready", 300)
        if sunrise:
            capture(vm, args, "boot-reveal", delay=0)
            vm.poll_interval = old_interval
        capture(vm, args, "installed-greeter")
        if sunrise:
            check_boot_sunrise(args.captures, args.encrypted)
        vm.keys(":river", "tab", ":" + password)
        if mark:
            mark("login_submit")
        vm.keys("ret")
        # Decrypting the compositor, fonts and clients under TCG is slow.
        vm.expect("[LUMEN] ready", 300)
        vm.expect("[DOCK] ready", 150)
        capture(vm, args, "installed")
        data = vm.log.read_bytes()
        if args.encrypted:
            # A fallback to one CPU would hide the writeback deadlock.
            cpus = getattr(args, "cpus", 2)
            assert f"[SMP] OK: {cpus} CPUs online".encode() in data, "unexpected guest CPU count"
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


def timed_sign_in(vm, args, target, password):
    """Measure an installed desktop boot from QEMU launch, including firmware.

    Guest [PROF] and [BOOT] timestamps have different origins. Sample serial
    arrivals on the host even while the input driver is typing or sleeping.
    Keep only named timestamps, never input or serial contents, in the report.
    """
    from concurrent.futures import ThreadPoolExecutor
    from threading import Event

    markers = {
        "firmware_start_efi": b"BdsDxe: starting Boot",
        "kernel_serial": b"[SERIAL] OK:",
        "mounted": b"[EXT3] OK: mounted " if args.journal else b"[EXT2] OK: mounted ",
        "kernel": b"[BOOT] kernel init:",
        "vigil": b"ms vigil-enter",
        "services": b"ms services-spawned",
        "greeter": b"[BASTION] greeter ready",
        "lumen": b"ms lumen-enter",
        "wallpaper": b"ms lumen-wallpaper",
        "ready": b"[LUMEN] ready",
        "dock": b"[DOCK] ready",
        "shell": b"[SHELL] ready",
    }
    if args.encrypted:
        markers.update(prompt=b"Unlock LoricaOS root:", unlocked=b"[CRYPT] OK: encrypted root unlocked")
    if getattr(args, "bios", False):
        del markers["firmware_start_efi"]
    if getattr(args, "require_panels", False):
        markers["panels"] = b"ms lumen-panels"

    def elapsed():
        return round((time.monotonic() - vm.started) * 1000)

    stop = Event()

    def observe():
        found = {}
        while True:
            final = stop.is_set()
            data = vm.log.read_bytes()
            now = elapsed()
            for name, text in markers.items():
                if name not in found and text in data:
                    found[name] = now
            if final or len(found) == len(markers):
                return found
            stop.wait(.005)

    inputs = {}

    def mark(name):
        inputs[name] = elapsed()

    with ThreadPoolExecutor(max_workers=1) as pool:
        observer = pool.submit(observe)
        interval = vm.poll_interval
        try:
            vm.poll_interval = .005
            sign_in(vm, args, target, password, mark=mark)
            # The shell can report before or after the dock. A sequential
            # expect alone misses the earlier line when the dock is last.
            if markers["shell"] not in vm.log.read_bytes():
                vm.expect("[SHELL] ready", 150)
            if "panels" in markers and markers["panels"] not in vm.log.read_bytes():
                vm.expect("ms lumen-panels", 150)
        finally:
            stop.set()
            vm.poll_interval = interval
        result = observer.result()
    missing = markers.keys() - result.keys()
    if missing:
        raise RuntimeError("Missing boot markers: " + ", ".join(sorted(missing)))
    result.update(inputs)
    result["desktop"] = max(result[key] for key in ("ready", "dock", "shell"))
    result["login_to_desktop"] = result["desktop"] - result["login_submit"]
    if "panels" in result:
        result["login_to_painted"] = max(result["panels"], result["desktop"]) - result["login_submit"]
    if args.encrypted:
        result["unlock_to_greeter"] = result["greeter"] - result["unlock_submit"]
        result["unlock_input"] = result["unlock_submit"] - result["prompt"]
    # Retain raw launch times and explicitly account for both input windows.
    # Enter, authentication, key derivation and all I/O stay in the totals.
    result["login_input"] = result["login_submit"] - result["greeter"]
    result["greeter_excluding_input"] = result["greeter"] - result.get("unlock_input", 0)
    if "panels" in result:
        result["painted_excluding_input"] = (result["greeter_excluding_input"] +
                                              result["login_to_painted"])
    return result


def compare_boot_times(before, after, limit=None):
    if before.get("accel", "tcg") != after.get("accel", "tcg"):
        raise ValueError("Boot timing profiles differ for acceleration")
    if before.get("firmware", "uefi") != after.get("firmware", "uefi"):
        raise ValueError("Boot timing profiles differ for firmware")
    if before.get("clean_shutdown", False) != after.get("clean_shutdown", False):
        raise ValueError("Boot timing profiles differ for shutdown")
    for key in ("units", "clock", "cpus", "encrypted", "journal", "nvme4k"):
        if before[key] != after[key]:
            raise ValueError(f"Boot timing profiles differ for {key}")
    def sample_median(report, key):
        values = [row[key] for row in report["boots"]]
        if not values or any(type(v) is not int or v <= 0 for v in values):
            raise ValueError(f"Expected positive millisecond samples for {key}")
        return median(values)

    failed = []
    for key, label in (("greeter", "launch to greeter"), ("login_to_desktop", "login to desktop")):
        old, new = sample_median(before, key), sample_median(after, key)
        percent = (new - old) * 100 / old
        print(f"boot median {label}: {old:g} -> {new:g} ms ({percent:+.1f}%)")
        if limit is not None and percent > limit:
            failed.append(label)
    if failed:
        raise RuntimeError(f"Boot regression above {limit}% for " + ", ".join(failed))


def shutdown_desktop(vm, directory):
    """Power down through the guest after timing, keeping repeat boots clean."""
    power = runpy.run_path(str(Path(__file__).with_name("test-power.py")))
    with power["observe"](directory) as control:
        ui = power["Desktop"](vm, None)
        time.sleep(.7)
        vm.keys("esc")
        ui.click(30, 17)
        ui.click(100, 366)
        vm.expect("[LUMEN] confirm shutdown", 10)
        control.arm()
        vm.keys("tab", "ret")
        vm.expect("[LUMEN] dispatch shutdown", 10)
        vm.expect("[POWER] all children reaped", 20)
        vm.expect("[POWER] synced; requesting shutdown attempt=1", 20)
        vm.expect("[AEGIS] System halted.", 10)
        control.expect("shutdown")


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
    admin = "testpass"
    if args.desktop:
        # Prove ordinary admin changes still work on disk. Authenticate
        # the following login reset with the new value to verify it stuck.
        admin = "otherpass"
        start = vm.line("adminpw && sleep 30")
        for value in ("testpass", admin, admin):
            time.sleep(5 if args.encrypted else .7)
            vm.keys(":" + value, "ret")
        interrupt_started(vm, start, settle=5 if args.encrypted else 1)
        capture(vm, args, "installed-adminpw")
    start = vm.line("adminpw --login river" + (" && sleep 30" if args.desktop else ""))
    for prompt, value in (("admin password:", admin), ("New login password:", "newpass"),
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


def check_lifecycle_disk(directory, disk, sector, args):
    """Inspect the stopped disk independently after the second sign-in."""
    from catalog_guest import file_bytes
    fs = check_disk(directory, disk, sector, args.encrypted, args.desktop, decrypt=args.encrypted)
    if fs is None:
        raise RuntimeError("lifecycle: independent root filesystem inspection was skipped")
    expected = b"riverdocument" if args.desktop else b"riverdocument\n"
    assert file_bytes(fs, "home/river/untitled.txt") == expected, \
        "lifecycle: /home/river/untitled.txt does not match the exact saved bytes"
    if args.encrypted:
        print("lifecycle: independent decrypted root check PASS (exact document bytes, live files absent)")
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


def journal_fixture(directory, args, stage):
    """Operate only on this test's stopped, disposable installation. Stage
    an independent native transaction or verify its exact home bytes."""
    disk = directory / "disk.raw"
    image = directory / "journal.ext3"
    start = 9 << 20
    key = None
    if args.encrypted:
        with disk.open("rb") as f:
            f.seek(start)
            key = cryptroot_key(f)
            start = f.tell()

    size = disk.stat().st_size
    sector = 4096 if args.nvme4k else 512
    length = ((size - 16384 - sector - start) // 4096) * 4096

    def transfer(src, dst, encrypt):
        if key is not None:
            transfer_cryptroot(src, dst, length, key, encrypt=encrypt)
        else:
            for _ in range(length // 4096):
                dst.write(src.read(4096))

    with disk.open("rb") as src, image.open("wb") as dst:
        src.seek(start)
        transfer(src, dst, False)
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
        transfer(src, dst, True)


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
    firmware = "bios" if getattr(args, "bios", False) else "uefi"
    if firmware == "uefi" or getattr(args, "live_uefi", False):
        (directory / "code.fd").write_bytes(args.code.read_bytes())
        (directory / "vars.fd").write_bytes(args.vars.read_bytes())
    target = "nvme0" if args.nvme4k else "vblk0"
    with boot(directory, args, True) as vm:
        try:
            startup_bytes = install(vm, args, target, untouched)
        finally:
            if args.captures:
                shutil.copyfile(vm.log, args.captures / "live.log")
    if args.audio:
        save_audio(directory / "installer.wav", args.captures, skip=startup_bytes)
    if args.lifecycle:
        assert digest(other) == untouched[other], "non-target disk changed"
        print(f"installer: {target} selected, non-target disk intact")
    sector = 4096 if args.nvme4k else 512
    fs=check_disk(directory, disk, sector, args.encrypted, args.desktop)
    if fs:
        if args.startup_chime:
            source = Path(__file__).resolve().parents[1] / "rootfs-desktop/usr/share/startup.mp3"
            actual = subprocess.run(["debugfs", "-R", "cat /usr/share/startup.mp3", fs],
                                    capture_output=True, check=True).stdout
            assert actual and actual == source.read_bytes(), "installed startup MP3 differs from source"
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
    timings = []
    clean = getattr(args, "clean_shutdown", False)
    for attempt in range(1,args.signin_boots+1):
        with boot(directory, args, False, network_profile=args.network_profile, power=clean) as vm:
            try:
                if args.boot_timings:
                    result = timed_sign_in(vm, args, target, "testpass")
                    timings.append(result)
                    print(f"boot {attempt}: launch to greeter {result['greeter']} ms, "
                          f"login to desktop {result['login_to_desktop']} ms")
                else:
                    sign_in(vm, args, target, "testpass")
                if args.startup_chime:
                    wait_for_startup(vm, args, f"installed-{attempt}")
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
                if clean:
                    if b"was not cleanly unmounted" in vm.log.read_bytes():
                        raise RuntimeError("Unclean filesystem in clean boot series")
                    shutdown_desktop(vm, directory)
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
    if args.boot_timings:
        qemu_version = subprocess.check_output(["qemu-system-x86_64", "--version"],
                                               text=True).splitlines()[0]
        report = dict(units="ms", clock="host monotonic", cpus=args.cpus, firmware=firmware,
                      accel=getattr(args, "accel", "tcg"), qemu=qemu_version, sha256=digest(args.iso).hex(),
                      encrypted=args.encrypted, journal=args.journal, nvme4k=args.nvme4k,
                      clean_shutdown=clean, boots=timings)
        args.boot_timings.write_text(json.dumps(report, indent=2) + "\n")
        if args.boot_baseline:
            compare_boot_times(json.loads(args.boot_baseline.read_text()), report,
                               args.boot_regression_pct)
    print(f"installer: PASS (installation, disk-only {firmware.upper()} boot and new account sign-in)")
    if args.replay == "boot":
        journal_fixture(directory, args, False)
    if args.lifecycle:
        with boot(directory, args, False) as vm:
            sign_in(vm, args, target, "newpass")
            if args.startup_chime:
                wait_for_startup(vm, args, "installed-2")
            second_session(vm, args)
            if args.jobs:
                check_session(vm, args.desktop, "river")
        check_lifecycle_disk(directory, disk, sector, args)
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
    parser.add_argument("--live-uefi", action="store_true",
                        help="boot the live ISO under OVMF UEFI (default BIOS), independently of --bios")
    parser.add_argument("--bios", action="store_true",
                        help="boot the installed 512-byte-sector disk with the default PC BIOS")
    parser.add_argument("--cpus", type=int, choices=(1, 2), default=2,
                        help="virtual CPUs for both live and installed boots (default 2)")
    parser.add_argument("--accel", choices=("tcg", "kvm"), default="tcg",
                        help="both live and installed guests use TCG/max or KVM/host")
    parser.add_argument("--audio", action="store_true",
                        help="capture installer sound through QEMU HDA and verify PCM output")
    parser.add_argument("--startup-chime", action="store_true",
                        help="verify Alpenglow via QEMU HDA on live and installed desktop boots")
    parser.add_argument("--boot-sunrise", action="store_true",
                        help="check the installed mountain scene and animated greeter in --captures")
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
                        help="stage a pending journal for boot replay or server-only offline recovery")
    parser.add_argument("--signin-boots", type=int, default=1, metavar="N",
                        help="require N consecutive disk-only sign-ins on the same installation")
    parser.add_argument("--clean-shutdown", action="store_true",
                        help="shut down in the desktop after each timed sign-in and verify guest S5")
    parser.add_argument("--require-panels", action="store_true",
                        help="also time the first presentation of both panels (new desktop builds)")
    parser.add_argument("--boot-timings", type=Path, metavar="FILE",
                        help="write installed --desktop boot times as JSON, in host milliseconds "
                             "from QEMU launch, for each --signin-boots trial")
    parser.add_argument("--boot-baseline", type=Path, metavar="FILE",
                        help="compare --boot-timings against an earlier JSON report on the same host "
                             "and profile, using median launch-to-greeter and login-to-desktop times")
    parser.add_argument("--boot-regression-pct", type=int, metavar="PERCENT",
                        help="fail if either median exceeds --boot-baseline by more than this percent "
                             "(default: report only)")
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
    if options.desktop and options.replay == "offline":
        parser.error("desktop offline journal replay is unsupported. "
                     "Use --journal --replay offline on server or --desktop --journal --replay boot on desktop.")
    if options.boot_timings and (not options.desktop or options.lifecycle):
        parser.error("--boot-timings requires --desktop without --lifecycle")
    if options.require_panels and not options.boot_timings:
        parser.error("--require-panels needs --boot-timings")
    if options.clean_shutdown and (not options.boot_timings or options.network_profile or
                                   options.jobs or options.replay or options.catalog_desktop):
        parser.error("--clean-shutdown requires a standalone --boot-timings run")
    if options.boot_baseline and (not options.boot_timings or not options.boot_baseline.is_file()
                                  or options.boot_baseline.resolve() == options.boot_timings.resolve()):
        parser.error("--boot-baseline requires an existing report and a distinct --boot-timings file")
    if options.boot_regression_pct is not None and (not options.boot_baseline
            or not math.isfinite(options.boot_regression_pct) or options.boot_regression_pct < 0):
        parser.error("--boot-regression-pct requires --boot-baseline and a nonnegative percentage")
    if options.audio and not options.desktop:
        parser.error("--audio requires --desktop")
    if options.startup_chime and not options.desktop:
        parser.error("--startup-chime requires --desktop")
    if options.boot_sunrise and not (options.desktop and options.captures):
        parser.error("--boot-sunrise requires --desktop and --captures DIR")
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
    if options.replay and (not options.journal or options.large_disk):
        parser.error("--replay needs --journal and a normal-size disk")
    if options.large_disk and (options.encrypted or options.catalog_desktop):
        parser.error("--large-disk requires plaintext offline inspection without catalog staging")
    if options.settings and (not options.desktop or not options.lifecycle or options.encrypted):
        parser.error("--settings needs --desktop --lifecycle and plaintext offline inspection")
    if options.documents and (not options.desktop or not options.lifecycle or options.encrypted):
        parser.error("--documents needs --desktop --lifecycle and plaintext offline inspection")
    if options.session and not options.desktop:
        parser.error("--session requires --desktop")
    if options.bios and options.nvme4k:
        parser.error("native 4 KiB disks require UEFI")
    if not options.iso.is_file() or ((not options.bios or options.live_uefi) and
                                     not all(p.is_file() for p in (options.code, options.vars))):
        parser.error("expected a live ISO and regular UEFI --code and --vars files")
    if options.expect_kernel_change and not options.catalog_desktop:
        parser.error("--expect-kernel-change requires --catalog-desktop")
    if options.catalog_desktop and (options.desktop or options.encrypted or options.lifecycle
                                    or not options.catalog_desktop.is_file()):
        parser.error("--catalog-desktop requires a desktop ISO and plaintext server setup")
    if options.encrypted and (options.lifecycle or options.replay):
        try:
            from cryptography.hazmat.primitives.ciphers import modes
        except ImportError:
            parser.error("encrypted lifecycle and replay inspection require Python cryptography")
        if not hasattr(modes, "XTS"):
            parser.error("encrypted lifecycle and replay inspection require cryptography with AES-XTS")
    with tempfile.TemporaryDirectory() as tmp:
        run(options, Path(tmp))
