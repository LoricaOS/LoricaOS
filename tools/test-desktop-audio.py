#!/usr/bin/env python3
"""Check the screenshot mix on a diskless x86 desktop ISO with live autologin.

Compare this boot's chime to two Tunes replays, one with a mixed shutter
and one paused and resumed via Alt+F8. Record a reference shutter while idle.
All four recordings take the same emulated HDA path.
"""
import argparse
from pathlib import Path
import re
import runpy
import struct
import time

from qemu_guest import qemu


save_audio = runpy.run_path(str(Path(__file__).with_name("test-installer.py")))["save_audio"]
SECOND = 48000 * 4  # bytes of 48 kHz stereo PCM16


def onset(data):
    # QEMU may drop the silent end of a stream when the DMA stops.
    for i, (left, right) in enumerate(struct.iter_unpack("<hh", data)):
        if max(abs(left), abs(right)) > 128:
            return data[4*i:]
    raise RuntimeError("Silent HDA segment")


def verify(track, mixed, cue):
    if min(len(track), len(mixed)) < 39*SECOND//10 or len(cue) < SECOND//4:
        raise RuntimeError("Truncated chime, playback or shutter")

    # Isolate the added sound. This detects a dropped cue, a cue played
    # instead of the track, and a pause or restart during the screenshot.
    residual = bytearray(min(len(track), len(mixed)))
    for i, (music, actual) in enumerate(zip(struct.iter_unpack("<h", track),
                                          struct.iter_unpack("<h", mixed))):
        struct.pack_into("<H", residual, 2*i, (actual[0] - music[0]) & 0xffff)
    start = residual.find(cue[:SECOND//4])
    if start % 4 or not SECOND//2 <= start <= 3*SECOND:
        raise RuntimeError("No 250 ms stereo shutter match inside Tunes playback")
    # Allow the quiet attack before threshold and the rest of the short cue.
    if any(residual[:start-SECOND//10]) or any(residual[start+SECOND//2:]):
        raise RuntimeError("Unexpected change to the music outside the screenshot cue")
    if not any(abs(s) > 128 for s, in struct.iter_unpack("<h", track[start:start+SECOND//4])):
        raise RuntimeError("No music underneath the screenshot cue")
    return start * 1000 // SECOND


def verify_pause(track, before, silence, after, log):
    paused = re.findall(rb"\[TUNES\] paused (\d+)ms", log)
    resumed = re.findall(rb"\[TUNES\] resumed (\d+)ms", log)
    if len(paused) != 1 or resumed != paused:
        raise RuntimeError(f"Expected a single pause and resume at the same position: {paused}, {resumed}")
    elapsed = int(paused[0])
    if not 350 <= elapsed <= 2500:
        raise RuntimeError(f"Expected pause during playback, got {elapsed} ms")
    # Once the hardware queue drains, QEMU may write silence or stop writing.
    if any(silence):
        raise RuntimeError("Tunes still audible while paused")
    prefix = onset(before)
    if len(prefix) < SECOND//2:
        raise RuntimeError("Missing Tunes audio before pause")
    if prefix[:SECOND//2] != track[:SECOND//2]:
        lost = next(i for i in range(0, SECOND//2, 4) if prefix[i:i+4] != track[i:i+4])
        raise RuntimeError(f"Unexpected audio before pause at stereo frame {lost//4}")
    # QEMU buffers some WAV writes and can drop a few frames as DMA restarts.
    # Locate one full second of resumed stereo PCM in the clean reference.
    # A restart, a seek or a decoder that kept running will land elsewhere.
    margin = SECOND//10
    sample = after[margin:margin+SECOND]
    pos = track.find(sample)
    if len(sample) != SECOND or pos < 0 or pos % 4:
        raise RuntimeError("Resumed playback does not match the clean track")
    gap = pos - margin - len(prefix)
    if abs(gap) > margin or abs(len(track) - pos - len(after) + margin) > margin:
        raise RuntimeError("Missing or repeated audio around pause or at track end")
    print(f"PASS: Alt+F8 paused and resumed at {elapsed} ms, silent hold, "
          f"resumed PCM matched within {abs(gap)*1000//SECOND} ms")


def capture(vm):
    vm.keys("sysrq")
    vm.expect("[LUMEN] screenshot picker", 5)
    vm.keys("ret")
    vm.expect("[LUMEN] screenshot saved ", 5)


def run(iso, captures):
    captures.mkdir(parents=True, exist_ok=False)
    wav = captures / "sound.wav"
    opts = ["-cdrom", str(iso.resolve()), "-boot", "order=d",
            "-audiodev", "wav,id=out,path=sound.wav,out.frequency=48000",
            "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=out"]
    with qemu(captures, "audio", opts) as vm:
        vm.expect("[BASTION] autologin OK", 60)
        vm.expect("[LUMEN] ready", 15)
        vm.expect("[BASTION] startup chime queued", 15)
        vm.keys("esc", "alt-spc", ":tunes", "ret")
        vm.expect("[TUNES] idle", 10)
        vm.keys("ctrl-o")
        vm.expect("[TUNES] chooser", 8)
        vm.keys("slash", ":usr", "slash", ":share", "slash", ":startup", "dot", ":mp3")
        play = wav.stat().st_size - 44
        vm.keys("ret")
        vm.expect("[TUNES] playing", 10)
        time.sleep(1)
        capture(vm)
        vm.expect("[AUDIO] mixed screenshot", 5)
        vm.command("screendump shutter.ppm")
        vm.expect("[TUNES] finished 4368ms silent=0", 12)
        time.sleep(.4)
        replay = wav.stat().st_size - 44
        vm.keys("r")
        vm.expect("[TUNES] playing", 8)
        time.sleep(.85)
        vm.keys("alt-f8")
        vm.expect("[TUNES] paused ", 3)
        time.sleep(1.2)
        paused = wav.stat().st_size - 44
        vm.command("screendump paused.ppm")
        # Show the desktop. A global key must also reach a hidden player.
        vm.keys("alt-d")
        time.sleep(.85)
        resumed = wav.stat().st_size - 44
        vm.keys("alt-f8")
        vm.expect("[TUNES] resumed ", 3)
        vm.keys("alt-d")
        vm.expect("[TUNES] finished 4368ms silent=0", 12)
        vm.keys("esc")
        vm.expect("[TUNES] exit", 8)
        time.sleep(.4)
        idle = wav.stat().st_size - 44
        capture(vm)
        vm.expect("[LUMEN] screenshot sound queued", 8)
        time.sleep(.8)
        log = vm.log.read_bytes()
        if (log.count(b"[AUDIO] mixed screenshot") != 1 or
                log.count(b"[LUMEN] screenshot sound queued") != 1 or b"PANIC" in log):
            raise RuntimeError("Expected one mixed cue and one idle cue in a clean boot")
    pcm = save_audio(wav, None)
    print(f"PCM byte offsets: mixed={play} replay={replay} paused={paused} resumed={resumed} idle={idle}")
    track = onset(pcm[:play])
    offset = verify(track, onset(pcm[play:replay]), onset(pcm[idle:]))
    verify_pause(track, pcm[replay:paused], pcm[paused:resumed], pcm[resumed:idle], log)
    print(f"PASS: 250 ms stereo shutter match at {offset} ms, uninterrupted 4368 ms Tunes track")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--captures", type=Path, required=True, help="new folder for serial, WAV and PPM")
    args = parser.parse_args()
    run(args.iso, args.captures)
