#!/usr/bin/env python3
"""Measure guest display traffic and command latency on an offline 1280x800 VM.

QEMU trace reaches RESOURCE_FLUSH or the device cursor command. This includes
host scheduling. QEMU timestamps the last command for each input. The
measurement ends before physical scanout and excludes monitor refresh.
Keep the same QEMU build and machine settings on both sides of a comparison.
"""
import argparse
from datetime import datetime
import hashlib
import json
from pathlib import Path
import re
import runpy
from statistics import median
import subprocess
import time

from qemu_guest import machine


Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]
FLUSH = re.compile(r"virtio_gpu_cmd_res_flush res 0x[13], w (\d+), h (\d+), x (\d+), y (\d+)")
MOVE = "virtio_gpu_update_cursor"
EVENTS = ["virtio_gpu_cmd_res_xfer_toh_2d", "virtio_gpu_cmd_res_flush", MOVE]
W, H = 1280, 800


def command_ms(event, sent):
    stamp = datetime.fromisoformat(event.split()[0].replace("Z", "+00:00"))
    latency = round((round(stamp.timestamp()*1e6)*1000-sent)/1e6,3)
    if latency <= 0 or latency > 2000:
        raise RuntimeError("Host wall clock changed during measurement")
    return latency


def sample(vm, trace, command, cursor):
    trace.seek(0, 2)
    start = time.monotonic_ns()
    sent = time.time_ns()
    vm.command(command)
    first = None
    data = ""
    # Wait for the actual display command. Keep all rectangles in a batch.
    while True:
        block = trace.read()
        now = time.monotonic_ns()
        if block:
            data += block
            if first is None and (FLUSH.search(data) or (cursor and MOVE in data)):
                first = now
        if first and now-start >= 65_000_000 and now-first >= 25_000_000:
            break
        if now-start > 2_000_000_000:
            raise RuntimeError(f"No display response to {command}: {data[-300:]}")
        time.sleep(.00025 if not first else .002)
    rects = [tuple(map(int,m)) for m in FLUSH.findall(data)]
    if any(not w or not h or x+w > W or y+h > H for w,h,x,y in rects):
        raise RuntimeError(f"Invalid flush geometry {rects}")
    if len(re.findall(r"res_xfer_toh_2d res 0x[13]\b", data)) != len(rects):
        raise RuntimeError(f"Unexpected transfer/flush pair: {data}")
    events = [line for line in data.splitlines() if FLUSH.search(line)]
    moves = [line for line in data.splitlines() if MOVE in line]
    if cursor and moves:
        events = moves
    if not events:
        raise RuntimeError("No display commands")
    # Count all rectangle submissions, through the final flush. The
    # device pointer can move before a dragged window finishes painting.
    latency = command_ms(events[-1], sent)
    tip = command_ms(moves[-1], sent) if moves else latency
    return dict(ms=latency, cursor=len(moves), tip_ms=tip if command.startswith("mouse_move") else None,
                bytes=sum(w*h*4 for w,h,x,y in rects), rectangles=rects)


def crop(pixels):
    # Exclude the clock and dock.
    return pixels[45*W*3:690*W*3]


def measure(vm, directory, count):
    ui = Desktop(vm, directory)
    vm.expect("[FB] OK: compositor mapped virtio-gpu backing 1280x800", 40)
    vm.expect("[DOCK] ready", 20)
    time.sleep(2)
    vm.keys("esc")
    time.sleep(.4)
    result = {}
    def series(name, commands):
        rows = []
        for i in range(count):
            rows.append(sample(vm, trace, commands[i%2], name=="pointer"))
        times = sorted(r["ms"] for r in rows)
        result[name] = dict(samples=rows, bytes=sum(r["bytes"] for r in rows),
                            median_ms=round(median(times),3), p95_ms=times[(95*len(times)-1)//100],
                            device_commands=sum(r["cursor"] for r in rows),
                            flushes=sum(len(r["rectangles"]) for r in rows))
        print(name, {k:v for k,v in result[name].items() if k != "samples"}, flush=True)

    with (directory/"trace").open() as trace:
        original = crop(ui.screen("start"))
        series("pointer", ("mouse_move 8 0", "mouse_move -8 0"))
        if original != crop(ui.screen("returned")):
            raise RuntimeError("Back-and-forth cursor movement changed the desktop")
        vm.keys("alt-spc", ":files", "ret")
        vm.expect("[FILES] connected 640x480", 10)
        time.sleep(.6)
        vm.keys("ctrl-f")
        time.sleep(.3)
        empty = crop(ui.screen("empty"))
        vm.keys("z")
        time.sleep(.2)
        filtered = crop(ui.screen("filtered"))
        if empty == filtered:
            raise RuntimeError("Filter did not change the Files contents")
        vm.keys("backspace")
        time.sleep(.3)
        series("filter", ("sendkey z 20", "sendkey backspace 20"))
        if crop(ui.screen("cleared")) != empty:
            raise RuntimeError("Clearing the filter did not restore Files")
        vm.keys("esc")
        # Move from the default centre (640,400) to the Files title.
        vm.command("mouse_move -120 -181")
        time.sleep(.3)
        vm.command("mouse_button 1")
        time.sleep(.2)
        origin = crop(ui.screen("pressed"))
        vm.command("mouse_move 16 0")
        time.sleep(.25)
        moved = crop(ui.screen("drag"))
        if sum(a!=b for a,b in zip(origin,moved)) < 30000:
            raise RuntimeError("Window did not move with the pointer")
        vm.command("mouse_move -16 0")
        time.sleep(.3)
        series("drag", ("mouse_move 16 0", "mouse_move -16 0"))
        vm.command("mouse_button 0")
        time.sleep(.4)
        ui.screen("released")
        if b"PANIC" in vm.log.read_bytes():
            raise RuntimeError("Guest panic")
    return result


def run(iso, directory, count):
    directory.mkdir(parents=True, exist_ok=False)
    (directory/"events").write_text("".join(x+"\n" for x in EVENTS))
    cmd = ["qemu-system-x86_64", "-machine", "q35", "-cpu", "max", "-smp", "2",
           "-m", "1536", "-vga", "none", "-device", "virtio-vga,xres=1280,yres=800",
           "-nic", "none", "-cdrom", str(iso.resolve()), "-boot", "order=d",
           "-object", "rng-random,id=rng0,filename=/dev/urandom",
           "-device", "virtio-rng-pci,rng=rng0", "-trace", "events=events,file=trace",
           "-msg", "timestamp=on"]
    with machine(directory, "desktop", cmd) as (vm, _):
        try:
            result = measure(vm, directory, count)
        except Exception:
            Desktop(vm, directory).screen("failed")
            raise
    # Compare the same interior interval of the startup animation. All
    # samples in this window must be complete, single-flush frames.
    startup = []
    for line in (directory/"trace").read_text().splitlines():
        rect = FLUSH.search(line)
        if not rect:
            continue
        stamp = datetime.fromisoformat(line.split()[0].replace("Z", "+00:00"))
        if not startup:
            origin = stamp
        elapsed = (stamp-origin).total_seconds()
        if elapsed > 1.45:
            break
        if tuple(map(int, rect.groups())) == (W,H,0,0):
            startup.append(round(elapsed*1000,3))
    middle = [x for x in startup if x >= 250]
    intervals = [round(b-a,3) for a,b in zip(middle,middle[1:])]
    if intervals:
        print("Startup mean ms per frame", round(sum(intervals)/len(intervals),3))
    report = dict(startup_intervals_ms=intervals, sha256=hashlib.sha256(iso.read_bytes()).hexdigest(),
                  qemu=subprocess.check_output([cmd[0],"--version"], text=True).splitlines()[0],
                  count=count, workloads=result)
    (directory/"results.json").write_text(json.dumps(report,indent=2)+"\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--count", type=int, default=40)
    args = parser.parse_args()
    if args.count < 2 or args.count % 2:
        parser.error("--count must be positive and even")
    run(args.iso, args.directory, args.count)
