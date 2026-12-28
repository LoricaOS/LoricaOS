#!/usr/bin/env python3
"""Check complete frames, partial updates and the device cursor in an offline live session."""
import argparse
from pathlib import Path
import re
import runpy
import time

from qemu_guest import machine


Desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop.py")))["Desktop"]
TRANSFER = "virtio_gpu_cmd_res_xfer_toh_2d"
SELECT = "virtio_gpu_cmd_set_scanout"
FLUSH = "virtio_gpu_cmd_res_flush"
CURSOR = "virtio_gpu_update_cursor"
FULL = (1280, 800, 0, 0)
RECT = re.compile(r"res 0x([13]), w (\d+), h (\d+), x (\d+), y (\d+)")


def check_commands(lines):
    """Every frame transfer targets the back buffer, every patch the visible one."""
    visible = pending = None
    switched = False
    for line in lines:
        if line.startswith(CURSOR) or line == TRANSFER + " res 0x2":
            continue
        if line.startswith(TRANSFER) and pending is None:
            pending = line.split("0x")[-1]
            continue
        match = RECT.search(line)
        if not match or match[1] != pending:
            raise RuntimeError(f"Expected transfer before scanout/flush: {line}")
        w, h, x, y = rect = tuple(map(int, match.groups()[1:]))
        if not w or not h or x+w > FULL[0] or y+h > FULL[1]:
            raise RuntimeError(f"Invalid rectangle: {line}")
        if line.startswith(SELECT + " id 0, "):
            if switched or pending == visible or rect != FULL:
                raise RuntimeError(f"Expected a complete new scanout: {line}")
            visible, switched = pending, True
        elif line.startswith(FLUSH):
            if pending != visible or switched != (rect == FULL):
                raise RuntimeError(f"Flush on wrong buffer or unexpected flip: {line}")
            pending, switched = None, False
        else:
            raise RuntimeError(f"Unexpected trace: {line}")
    if pending:
        raise RuntimeError("Missing final flush")


def exercise(vm, directory):
    ui = Desktop(vm, directory)
    vm.expect("[FB] OK: compositor mapped virtio-gpu backing 1280x800", 40)
    vm.expect("[DOCK] ready", 20)
    time.sleep(1)
    vm.keys("esc")
    time.sleep(1)
    trace = directory / "trace"
    patched = set()

    def capture(name):
        # Exclude the clock and animated dock from exact pixel comparisons.
        return ui.screen(name)[45*1280*3:670*1280*3]

    def desktop_flushes(data):
        return {rid for rid, w, h, x, y in RECT.findall(data)
                if int(y) < 670 and int(y)+int(h) > 45}

    def key(code, name, full):
        offset = trace.stat().st_size
        vm.keys(code)
        time.sleep(.4)
        data = trace.read_bytes()[offset:].decode()
        if (SELECT in data) != full or FLUSH not in data:
            raise RuntimeError(f"Unexpected display traffic after {code}: {data}")
        if not full:
            resources = desktop_flushes(data)
            if len(resources) != 1:
                raise RuntimeError(f"Expected a partial Files update after {code}: {data}")
            patched.update(resources)
        return capture(name)

    desktop = capture("desktop")
    offset = trace.stat().st_size
    for delta in (8, -8):
        vm.command(f"mouse_move {delta} 0")
        time.sleep(.25)
    data = trace.read_bytes()[offset:].decode()
    positions = re.findall(CURSOR + r" scanout 0, x (\d+), y 400, move, res 0x2", data)
    if (len(positions) < 2 or positions[0] == positions[-1] or positions[-1] != "640"
            or desktop_flushes(data) or capture("returned") != desktop):
        raise RuntimeError(f"Device cursor did not move out and back independently: {data}")
    if key("alt-spc", "launcher", True) == desktop or key("esc", "closed", True) != desktop:
        raise RuntimeError("Launcher did not open and restore the desktop")

    vm.keys("alt-spc", ":files", "ret")
    vm.expect("[FILES] connected 640x480", 10)
    time.sleep(.8)
    empty = key("ctrl-f", "empty", False)
    filtered = key("z", "filtered", False)
    if filtered == empty:
        raise RuntimeError("Files filter did not change the view")
    # Three full repaints normally leave the other buffer visible. Compare
    # the partial result to a complete redraw, then undo on that buffer.
    for i in range(4):
        overlay = key("alt-spc", f"launcher-{i}", True)
        if overlay == filtered or key("x", f"query-{i}", True) == overlay:
            raise RuntimeError("Launcher or its query did not render")
        if key("esc", f"restored-{i}", True) != filtered:
            raise RuntimeError("Complete redraw changed the filtered Files view")
        if key("backspace", f"cleared-{i}", False) != empty:
            raise RuntimeError("Partial update failed to restore the original Files view")
        if i >= 1 and patched == {"1", "3"}:
            break
        if key("z", f"refiltered-{i}", False) != filtered:
            raise RuntimeError("Repeated filter produced different pixels")
    else:
        raise RuntimeError(f"Files did not exercise both scanouts: {patched}")
    if b"PANIC" in vm.log.read_bytes():
        raise RuntimeError("Guest panic")
    lines = trace.read_text().splitlines()
    check_commands(lines)
    print(f"PASS {sum(line.startswith(SELECT) for line in lines)} complete scanouts, "
          "partial Files updates, pixel restoration and device cursor")


def run(iso, directory):
    directory.mkdir(parents=True, exist_ok=False)
    (directory / "events").write_text("\n".join((TRANSFER, SELECT, FLUSH, CURSOR)) + "\n")
    cmd = ["qemu-system-x86_64", "-machine", "q35", "-cpu", "max", "-smp", "2",
           "-m", "1536", "-vga", "none", "-device", "virtio-vga,xres=1280,yres=800",
           "-nic", "none", "-cdrom", str(iso.resolve()), "-boot", "order=d",
           "-object", "rng-random,id=rng0,filename=/dev/urandom",
           "-device", "virtio-rng-pci,rng=rng0", "-trace", "events=events,file=trace"]
    with machine(directory, "desktop", cmd) as (vm, _):
        exercise(vm, directory)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    run(args.iso, args.directory)
