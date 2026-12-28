#!/usr/bin/env python3
"""Live session hardware checks, disposable USB hotplug and idle display.

Boot from a desktop ISO. No hard disk, host USB passthrough, networking or
installer write actions. Requires qemu-system-x86_64 on PATH.
"""
import argparse
from array import array
from pathlib import Path
import re
import runpy
import shutil
import sys
import tempfile
import time

from qemu_guest import qemu

Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]


def stereo_test(wav, start, end, channel):
    """Look for isolated 500 Hz audio in the requested side of HDA scanout."""
    samples = array("h")
    samples.frombytes(wav.read_bytes()[start:end])
    if sys.byteorder != "little":
        samples.byteswap()
    matches = 0
    # QEMU can introduce silence between guest DMA buffers. Require five
    # complete 20 ms windows of signal, without assuming playback latency.
    for i in range(0, len(samples)-1920, 1920):
        on = samples[i+channel:i+1920:2]
        off = samples[i+1-channel:i+1920:2]
        energy = sum(map(abs, on))
        if energy < 100*len(on) or sum(map(abs, off)) > energy//50:
            continue
        # A full 500 Hz period at 48 kHz should repeat, a half-period invert.
        if (sum(abs(a-b) for a, b in zip(on, on[96:])) < energy//10 and
                sum(abs(a+b) for a, b in zip(on, on[48:])) < energy//10):
            matches += 1
    if matches < 5:
        raise RuntimeError(f"Missing isolated 500 Hz tone on channel {channel+1} ({matches} blocks)")
    print(f"Channel {channel+1}: {20*matches} ms of isolated 500 Hz audio")


def inspect(vm):
    vm.expect("[HARDWARE] display=", 12)
    vm.expect("audio=2", 4)
    line = vm.log.read_bytes()[:vm.offset].splitlines()[-1]
    check = re.fullmatch(rb"\[HARDWARE\] display=2 network=\d+ drives=(\d+) audio=2", line)
    if not check:
        raise RuntimeError(f"Unexpected hardware reading: {line!r}")
    return int(check[1])


def workflow(vm, ui, wav):
    vm.expect("[BASTION] autologin OK", 65)
    vm.expect("[DOCK] ready", 20)
    time.sleep(1)
    vm.keys("esc", "ctrl-alt-i")
    vm.expect("[LUMEN] installer ready", 15)
    time.sleep(1)
    ui.screen("welcome")
    vm.keys("h")
    before = inspect(vm)
    time.sleep(.8)
    vm.command("mouse_move 34 16")
    vm.keys("x")
    vm.command("device_add usb-storage,drive=sample,bus=xhci.0,id=stick")
    vm.expect("[SHELL] USB usb0 attached", 20)
    vm.keys("f")
    if inspect(vm) != before+1:
        raise RuntimeError("Setup didn't see newly attached storage")
    print("Setup: detected display, playback route and hotplugged USB storage")
    samples = []
    for index, key in enumerate(("l", "r")):
        start = wav.stat().st_size
        vm.keys(key)
        vm.expect(f"[HARDWARE] audio test {index+1}", 10)
        time.sleep(1.35)
        samples.append((start, wav.stat().st_size, index))
    vm.keys("s")
    vm.expect("[HARDWARE] saved /tmp/hardware-", 8)
    time.sleep(.5)
    ui.screen("hardware")
    vm.keys("ret")  # default Back button. Esc may first dismiss an arrival toast.
    vm.expect("[INSTALLER] screen=1", 8)
    time.sleep(.5)
    vm.keys("left")
    vm.expect("[INSTALLER] cancelled", 12)
    time.sleep(.5)
    vm.command("device_del stick")
    vm.expect("[SHELL] USB usb0 removed without eject", 20)
    time.sleep(.6)
    ui.screen("removed")
    print("Setup report exported. Surprise USB removal announced.")
    vm.keys("alt-spc", ":settings", "ret")
    vm.expect("[SETTINGS] connected", 12)
    vm.keys("ctrl-f", ":battery", "ret")
    vm.expect("[SETTINGS] page=Power", 8)
    vm.keys("ret")
    vm.expect("[SETTINGS] display and battery", 8)
    vm.keys("k")
    vm.expect("[POWER] settings keep-awake=1", 8)
    vm.keys("k")
    vm.expect("[POWER] settings keep-awake=0", 8)
    time.sleep(.4)
    lit = ui.screen("power")
    vm.keys("t")
    vm.expect("[POWER] preview keep-awake=0", 8)
    vm.expect("[POWER] dim", 12)
    time.sleep(.4)
    dim = ui.screen("dim")
    if not sum(lit)//8 < sum(dim) < sum(lit)*2//3:
        raise RuntimeError("Display failed to dim")
    vm.expect("[POWER] blank", 12)
    time.sleep(.45)
    if any(ui.screen("blank")):
        raise RuntimeError("Blank scanout still contains visible pixels")
    vm.keys("k")  # this key should only wake, not toggle Keep awake
    vm.expect("[POWER] wake", 6)
    time.sleep(.6)
    if sum(ui.screen("wake")) < sum(lit)*9//10:
        raise RuntimeError("Wake didn't restore original brightness")
    if b"[POWER] settings" in vm.log.read_bytes()[vm.offset:]:
        raise RuntimeError("Wake key also triggered a setting change")
    vm.keys("esc", "alt-w")
    vm.expect("[SETTINGS] exit", 8)
    if b"PANIC" in vm.log.read_bytes():
        raise RuntimeError("Guest panic")
    print("Battery settings: keep awake, dim, full blank and wake with key consumed")
    return samples


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path, help="Save PPM frames, diagnostic WAV and serial log")
    args = parser.parse_args()
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        wav = root/"sound.wav"
        with (root/"sample.raw").open("wb") as image:
            image.truncate(64*1024*1024)
        options = ["-cdrom", str(args.iso.resolve()), "-boot", "order=d",
                   "-audiodev", "wav,id=out,path=sound.wav,out.frequency=48000",
                   "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=out",
                   "-device", "qemu-xhci,id=xhci",
                   "-drive", "if=none,id=sample,format=raw,file=sample.raw"]
        try:
            with qemu(root, "platform", options) as vm:
                ui = Desktop(vm, args.captures)
                try:
                    samples = workflow(vm, ui, wav)
                except Exception:
                    if args.captures:
                        ui.screen("failed")
                    raise
            for sample in samples:
                stereo_test(wav, *sample)
        finally:
            if args.captures:
                for output in (root/"platform.log", wav):
                    if output.exists():
                        shutil.copyfile(output, args.captures/output.name)
    print("Live platform checks PASS")


if __name__ == "__main__":
    main()
