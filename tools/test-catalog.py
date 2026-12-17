#!/usr/bin/env python3
"""Exercise the v2 desktop. Optional workflows require separate test media.

No host drives or external network. The Herald test only accepts a fresh
throwaway installation with a file:///catalog repository and a test key.
"""
import argparse
import array
import hashlib
from pathlib import Path
import re
import runpy
import shutil
import struct
import tempfile
import time

from catalog_guest import database, file_bytes
from job_control import interrupt_started
from qemu_guest import qemu
from sdk_package import check as check_sample


def shot(vm, args, name):
    time.sleep(.45)
    if args.captures:
        vm.command("screendump frame.ppm")
        shutil.copyfile(vm.log.parent / "frame.ppm", args.captures / (name + ".ppm"))


def launch(vm, name, tag):
    vm.keys("alt-spc", ":" + name, "ret")
    vm.expect(f"[{tag}] connected", 12)
    time.sleep(.5)


def close(vm, tag):
    vm.keys("esc")
    vm.expect(f"[{tag}] exit", 8)
    time.sleep(.5)


def calendar(vm, args):
    launch(vm, "calendar", "CAL")
    vm.keys("shift-q", ":uarterly", "spc", ":review", "ret")
    vm.expect("[CAL] saved ", 6)
    vm.expect("notes=1", 5)
    vm.keys("right", ":unsaved", "left")
    vm.expect("[CAL] review", 6)
    shot(vm, args, "review-note")
    vm.keys("ret")
    vm.expect("[CAL] cancelled", 5)
    vm.keys("esc")  # revert
    close(vm, "CAL")
    launch(vm, "calendar", "CAL")
    vm.expect("notes=1", 6)
    shot(vm, args, "calendar")
    close(vm, "CAL")
    print("Calendar: PASS (Q input, save, cancel, revert, reopen)")


def media(vm, args):
    launch(vm, "files", "FILES")

    def open_file(name, tag):
        vm.keys("ctrl-o")
        vm.line(name)
        vm.expect("[FILES] open=/home/live/" + name, 10)
        vm.expect("[" + tag + "] connected", 12)
        vm.expect("[" + tag + "] loading", 8)

    for ext, tag in (("png", "IMG"), ("wav", "TUNES"), ("mp4", "VIDEO")):
        open_file("bad." + ext, tag)
        vm.expect(f"[{tag}] error: Unsupported or damaged file", 10)
        shot(vm, args, "bad-" + ext)
        vm.keys("ctrl-o")
        vm.expect(f"[{tag}] chooser", 5)
        vm.keys("esc")
        close(vm, tag)
    open_file("colors.png", "IMG")
    vm.expect("[IMG] finished", 8)
    vm.keys("1")
    shot(vm, args, "image")
    vm.keys("r")
    vm.expect("[IMG] rotated 360x640", 6)
    close(vm, "IMG")
    for name in ("tone.wav", "sample.mp3"):
        open_file(name, "TUNES")
        vm.expect("[TUNES] playing" if args.audio else "[TUNES] error: Audio output unavailable", 12)
        shot(vm, args, name.split(".")[1])
        if args.audio:
            vm.expect("[TUNES] finished", 15)
        close(vm, "TUNES")
    open_file("clip.mp4", "VIDEO")
    vm.expect("[VIDEO] playing", 12)
    shot(vm, args, "video")
    vm.expect("[VIDEO] finished 5000ms silent=" + ("0" if args.audio else "1"), 25)
    stats = re.search(rb"frames=(\d+) dropped=(\d+) audio-clock=(\d+) max-lag=(\d+)ms last-pts=(\d+)ms",
                      vm.log.read_bytes())
    assert stats and int(stats[1]) + int(stats[2]) == 60 and int(stats[5]) > 4800
    assert (int(stats[3]) > 0) == args.audio and int(stats[1]) >= 45, stats.groups()
    print("Video:", stats[0].decode())
    vm.keys("spc")
    vm.expect("[VIDEO] playing", 10)
    vm.keys("minus")
    vm.expect("[VIDEO] volume=95", 5)
    vm.keys("s")
    vm.expect("[VIDEO] stopped", 5)
    vm.keys("r")
    vm.expect("[VIDEO] loading", 8)
    close(vm, "VIDEO")
    close(vm, "FILES")
    print("Media: PASS (Files, errors, chooser, rotation, WAV, MP3, video, volume, stop and replay)")


def check_sound(path):
    # Some QEMU wav backends leave RIFF lengths at zero on monitor quit.
    # Check the PCM format and actual samples rather than trusting the sizes.
    raw = path.read_bytes()
    assert raw[:4] == b"RIFF" and raw[8:16] == b"WAVEfmt " and raw[36:40] == b"data"
    fmt, channels, rate, _, _, bits = struct.unpack_from("<HHIIHH", raw, 20)
    assert (fmt, channels, bits) == (1, 2, 16)
    pcm = array.array("h", raw[44:])[::2]
    # Each source has ~3s of a known tone. Match whole half-second
    # intervals, allowing for startup, device buffering and the final replay.
    tones = []
    for i in range(0, len(pcm) - rate//2, rate//2):
        block = pcm[i:i+rate//2]
        hz = 2 * sum(a < 0 <= b for a, b in zip(block, block[1:]))
        if max(block) > 200:
            tones.append(hz)
    assert sum(475 <= n <= 555 for n in tones) >= 7, tones
    assert sum(295 <= n <= 360 for n in tones) >= 3, tones
    print("PCM: PASS (captured both 523 Hz audio and 330 Hz video tones)")


def extras(vm, args, stage):
    for name in ("feeds", "2048", "snake", "minesweeper"):
        launch(vm, name, name)
        if name == "feeds":
            vm.keys("r")
            vm.expect("[feeds] offline", 5)
            vm.keys("d", "esc")  # cancel removal
        elif name == "2048":
            vm.keys("left", "right", "down", "up", "u")
            vm.expect("[2048] undo", 5)
        elif name == "snake":
            vm.keys("spc", "down", "p")
            vm.expect("[snake] playing", 5)
            vm.expect("[snake] paused", 5)
        else:
            vm.keys("f", "f", "ret")
            vm.expect("[minesweeper] revealed=", 5)
            assert re.search(rb"\[minesweeper\] revealed=[1-9]", vm.log.read_bytes())
        shot(vm, args, stage + "-" + name)
        close(vm, name)
        print(f"{name}: PASS ({stage})")


def installed(args, work):
    installer = runpy.run_path(str(Path(__file__).with_name("test-installer.py")))
    args.desktop = args.session = True
    args.lifecycle = args.nvme4k = args.encrypted = False
    disk = work / "disk.raw"
    with disk.open("xb") as f:
        f.truncate(256 << 20)
    for source, dest in [(args.code, "code.fd"), (args.vars, "vars.fd")]:
        shutil.copyfile(source, work / dest)
    with installer["boot"](work, args, True) as vm:
        installer["install"](vm, args, "vblk0", {disk: installer["digest"](disk)})

    optional = ("feeds", "2048", "snake", "minesweeper")
    if args.sdk:
        archive = args.sdk.read_bytes()
        payload = check_sample(archive)

    def check(present, notes=True):
        fs = installer["check_disk"](work, disk, 512, False, True)
        assert file_bytes(fs, "etc/herald/sources.list") == b"file:///catalog stable main\n"
        records = database(fs)
        if args.sdk:
            assert ("milestone" in records) == present
            if present:
                assert records["milestone"].split("\t")[1:] == [
                    "1.0.0", "milestone", hashlib.sha256(archive).hexdigest()]
            owners = file_bytes(fs, "etc/aegis/herald/owners/milestone.list")
            if present:
                assert set(owners.decode().splitlines()) == set(payload)
            else:
                assert owners is None
            for path, (_, data) in payload.items():
                assert file_bytes(fs, path) == (data if present else None), path
            assert file_bytes(fs, "etc/aegis/caps.d/milestone") is None
            if notes:
                assert file_bytes(fs, "home/river/.milestone") == b"2\n"
            return
        for name in optional:
            package = "lumen-" + name
            assert (package in records) == present, package
            for path in (f"apps/{name}/{name}", f"apps/{name}/app.ini",
                         f"etc/aegis/caps.d/{name}", f"etc/aegis/herald/owners/{package}.list"):
                assert (file_bytes(fs, path) is not None) == present, path
        if notes:
            assert re.fullmatch(rb"\d{4}-\d\d-\d\d Quarterly review\n",
                                file_bytes(fs, "home/river/.calendar"))

    def herald(vm, command):
        # The graphical PTY does not echo to serial. Observe a conditional
        # foreground job, then check the actual filesystem after power-off.
        print("herald", command)
        start = vm.line("herald " + command + " && sleep 30")
        time.sleep(.9)
        vm.keys(":testpass", "ret")
        interrupt_started(vm, start, settle=4)

    check(False, False)
    for stage in ("install", "remove", "reinstall"):
        with installer["boot"](work, args, False) as vm:
            try:
                installer["sign_in"](vm, args, "vblk0", "testpass")
                time.sleep(.9)
                vm.keys("esc")
                if args.sdk:
                    if stage == "remove":
                        launch(vm, "milestone", "MILESTONE")
                        vm.expect("steps=2 error=0", 5)
                        close(vm, "MILESTONE")
                elif stage == "install":
                    calendar(vm, args)
                else:
                    launch(vm, "calendar", "CAL")
                    vm.expect("notes=1", 5)
                    close(vm, "CAL")
                launch(vm, "term", "TERM")
                if stage == "install":
                    herald(vm, "sync")
                for app in (["milestone"] if args.sdk else ["lumen-" + name for name in optional]):
                    action = "remove" if stage == "remove" else "install"
                    herald(vm, f"{action} {app}")
                shot(vm, args, stage + "-herald")
                vm.line("exit")
                vm.expect("[TERM] exit", 8)
                time.sleep(.5)
                if args.sdk and stage != "remove":
                    launch(vm, "milestone", "MILESTONE")
                    vm.command("mouse_move 420 160")
                    if stage == "install":
                        vm.expect("steps=0 error=0", 5)
                        vm.keys("ret", "spc", "ret", "tab", "ret")
                        for count in (1, 2, 3, 2):
                            vm.expect(f"[MILESTONE] saved steps={count}", 5)
                    else:
                        vm.expect("steps=2 error=0", 5)
                    shot(vm, args, stage + "-milestone")
                    close(vm, "MILESTONE")
                elif stage != "remove":
                    extras(vm, args, stage)
                vm.keys("ctrl-alt-t")
                time.sleep(.7)
                vm.line("sync")
                time.sleep(1)
                assert b"PANIC" not in vm.log.read_bytes()
            except Exception:
                shot(vm, args, stage + "-failure")
                raise
            finally:
                if args.captures:
                    shutil.copyfile(vm.log, args.captures / (stage + ".log"))
        check(stage != "remove")
        print(stage + ": PASS (offline records, files and saved user data)")


def main():
    if not __debug__:
        raise SystemExit("Assertions required")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--optional", action="store_true", help="install disposable offline catalog fixture")
    mode.add_argument("--sdk", type=Path, metavar="MILESTONE.hpkg", help="test the sample on SDK media")
    mode.add_argument("--media", action="store_true", help="exercise the synthetic media fixture")
    parser.add_argument("--audio", action="store_true", help="use emulated HDA and inspect its PCM output")
    parser.add_argument("--code", type=Path)
    parser.add_argument("--vars", type=Path)
    args = parser.parse_args()
    if args.audio and not args.media:
        parser.error("--audio requires --media")
    if not args.iso.is_file() or ((args.optional or args.sdk) and not (args.code and args.vars)):
        parser.error("expected a test ISO; --optional and --sdk also require --code and --vars UEFI firmware")
    if args.captures:
        args.captures.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        if args.optional or args.sdk:
            installed(args, work)
            return
        opts = ["-cdrom", str(args.iso.resolve()), "-boot", "order=d"]
        if args.audio:
            opts += ["-audiodev", "wav,id=sound,path=sound.wav", "-device", "intel-hda",
                     "-device", "hda-duplex,audiodev=sound"]
        with qemu(work, "catalog", opts) as vm:
            vm.expect("[BASTION] greeter ready", 55)
            vm.keys(":live", "tab", ":live", "ret")
            vm.expect("[DOCK] ready", 22)
            time.sleep(.8)
            vm.keys("esc")
            vm.command("mouse_move 420 160")
            if args.media:
                media(vm, args)
            else:
                calendar(vm, args)
                for name, tag in (("images", "IMG"), ("tunes", "TUNES"), ("video", "VIDEO")):
                    launch(vm, name, tag)
                    vm.expect(f"[{tag}] idle", 6)
                    shot(vm, args, name)
                    vm.keys("ctrl-o")
                    vm.expect(f"[{tag}] chooser", 5)
                    vm.keys("esc")
                    close(vm, tag)
                print("Media: PASS (no argument, open, cancel and close)")
            assert b"PANIC" not in vm.log.read_bytes()
        if args.audio:
            check_sound(work / "sound.wav")


if __name__ == "__main__":
    main()
