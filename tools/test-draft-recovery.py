#!/usr/bin/env python3
"""Interrupt real Editor and Calendar windows on a disposable UEFI installation.

The guest syncs before QEMU is stopped. Check explicit drafts, the Editor's
idle checkpoint and independent edits to the originals. No existing disks or
host accounts. Use --explicit-only for earlier clients without idle recovery.
"""
import argparse
from datetime import date, timedelta
from pathlib import Path
import re
import runpy
import time

from catalog_guest import file_bytes
from job_control import interrupt
from session_accounts import (PASSWORDS, PRIMARY, SECONDARY, check_boot, check_owner,
                              installed_primary, installer)


desktop = runpy.run_path(str(Path(__file__).with_name("test-desktop-accounts.py")))


def login(vm, user):
    vm.expect("[BASTION] greeter ready", 90)
    vm.keys(":" + user, "tab", ":" + PASSWORDS[user])
    start = vm.log.stat().st_size
    vm.keys("ret")
    desktop["ready"](vm, start)
    time.sleep(.7)
    vm.keys("esc")


def launch(vm, name, tag, offer=False):
    vm.offset = start = vm.log.stat().st_size
    vm.keys("alt-spc", ":" + name, "ret")
    vm.expect(f"[{tag}] connected", 15)
    # Both apps decide whether to offer a draft before their first frame.
    if vm.log.read_bytes()[start:vm.offset].count(f"[{tag}] recovery offered".encode()) != int(offer):
        raise RuntimeError(f"{name}: expected recovery offer={offer}")
    time.sleep(.55)


def close(vm, tag):
    vm.keys("esc")
    vm.expect(f"[{tag}] exit", 8)
    time.sleep(.6)


def flush(vm):
    vm.keys("ctrl-alt-t")
    time.sleep(1)
    vm.offset = vm.log.stat().st_size
    interrupt(vm, "checkpoint", "sync && sleep 30", settle=1.5)
    vm.keys("ctrl-alt-t")
    time.sleep(.6)


def interrupt_clients(vm, explicit_only):
    login(vm, PRIMARY)
    launch(vm, "term", "TERM")
    desktop["provision"](vm)
    vm.line("echo original > untitled.txt")
    vm.line("exit")
    vm.expect("[TERM] exit", 12)
    time.sleep(.6)
    launch(vm, "editor", "EDIT")
    vm.keys("ctrl-a", ":one", "ctrl-d")
    vm.expect("[EDIT] draft kept", 8)
    vm.keys(":two", "ctrl-d")
    vm.expect("[EDIT] draft kept", 8)
    if explicit_only:
        vm.keys(":unpublished")
    else:
        vm.keys(":three")
        vm.expect("[EDIT] recovery checkpoint tab=1 bytes=11", 10)

    launch(vm, "calendar", "CAL")
    vm.keys(":today", "ret")
    vm.expect("[CAL] saved ", 8)
    vm.expect("notes=1", 5)
    match = re.search(rb"\[CAL\] saved (\d{4}-\d\d-\d\d) notes=1", vm.log.read_bytes())
    if not match:
        raise RuntimeError("missing initial note date")
    today = date.fromisoformat(match[1].decode())
    vm.keys("right", ":next", "ctrl-d")
    vm.expect("[CAL] draft kept", 8)
    vm.keys(":unpublished")

    # These ordinary guest writes occur AFTER the stored generations.
    vm.keys("ctrl-alt-t")
    time.sleep(1)
    vm.line("echo external > untitled.txt")
    vm.line(f"echo {today} newer > .calendar")
    vm.offset = vm.log.stat().st_size
    interrupt(vm, "before interruption", "sync && sleep 30", settle=1.5)
    return today


def verify(work, today, recovered, explicit_only):
    image = installer["check_disk"](work, work / "disk.raw", 512, False, True)
    notes = f"{today} newer\n"
    if recovered:
        notes += f"{today + timedelta(days=1)} next\n"
    checkpoint = b"onetwo" if explicit_only else b"onetwothree"
    for name, expected in (("untitled.txt", b"external\n"), (".calendar", notes.encode()),
                           ("copy.txt", checkpoint if recovered else None)):
        path = f"home/{PRIMARY}/{name}"
        if file_bytes(image, path) != expected:
            raise RuntimeError(f"unexpected {'recovered' if recovered else 'interrupted'} bytes: {path}")
        if expected is not None:
            check_owner(image, PRIMARY, "/" + path)
    check_owner(image, PRIMARY, f"/home/{PRIMARY}/.lorica-drafts", "directory")


def restore(vm, args):
    login(vm, SECONDARY)
    for name, tag in (("editor", "EDIT"), ("calendar", "CAL")):
        launch(vm, name, tag)
        close(vm, tag)
    desktop["sign_out"](vm)
    login(vm, PRIMARY)
    for name, tag in (("editor", "EDIT"), ("calendar", "CAL")):
        launch(vm, name, tag, offer=True)
        installer["capture"](vm, args, name + "-later")
        vm.keys("ret")
        vm.expect(f"[{tag}] draft deferred", 6)
        close(vm, tag)
        launch(vm, name, tag, offer=True)
        vm.keys("left", "ret")
        vm.expect(f"[{tag}] restored unsaved", 6)
        if tag == "EDIT":
            vm.keys("ctrl-s")
            vm.line("/missing/copy.txt")
            vm.expect("[EDIT] file error", 8)
            vm.keys("esc", "ctrl-s", "ctrl-u")
            vm.line("copy.txt")
            vm.expect(f"[EDIT] saved /home/{PRIMARY}/copy.txt", 8)
        else:
            vm.keys("ctrl-s")
            vm.expect("[CAL] conflict review", 8)
            vm.keys("ret")
            vm.expect("[CAL] cancelled", 8)
            vm.keys("ctrl-s", "tab", "ret")
            vm.expect("[CAL] saved ", 8)
            vm.expect("notes=2", 5)
        close(vm, tag)
        launch(vm, name, tag)
        vm.keys(":temporary", "ctrl-k")
        vm.expect(f"[{tag}] draft kept", 8)
        vm.expect(f"[{tag}] exit", 8)
        time.sleep(.6)
        launch(vm, name, tag, offer=True)
        vm.keys("tab", "ret")
        vm.expect(f"[{tag}] draft discarded", 8)
        close(vm, tag)
        launch(vm, name, tag)
        close(vm, tag)
    flush(vm)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("iso", type=Path)
    cli.add_argument("--code", type=Path, default="/usr/share/OVMF/OVMF_CODE_4M.fd")
    cli.add_argument("--vars", type=Path, default="/usr/share/OVMF/OVMF_VARS_4M.fd")
    cli.add_argument("--captures", type=Path)
    cli.add_argument("--explicit-only", action="store_true",
                     help="verify legacy Editor builds without idle checkpoints")
    options = cli.parse_args()
    if options.captures:
        options.captures.mkdir(parents=True, exist_ok=True)
    with installed_primary(options.iso, options.code, options.vars, desktop=True,
                           captures=options.captures) as (work, args):
        with installer["boot"](work, args, False) as vm:
            today = interrupt_clients(vm, options.explicit_only)
        check_boot(vm.log)
        vm.log.rename(work / "interrupted.log")
        verify(work, today, False, options.explicit_only)
        print("PASS: interrupted both dirty clients; external originals intact", flush=True)
        with installer["boot"](work, args, False) as vm:
            restore(vm, args)
        check_boot(vm.log)
        verify(work, today, True, options.explicit_only)
    print("PASS: other user, cold Later/Restore, failed save, note conflict, discard and exact bytes")


if __name__ == "__main__":
    main()
