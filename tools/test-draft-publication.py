#!/usr/bin/env python3
"""14.3E5: cold recover Editor and Calendar on either side of publication.

Only a fresh private UEFI installation. Require matching local builds before
linking the stop probes. Restore with the ordinary, unwrapped clients.
"""
import argparse
from datetime import date, timedelta
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess

from catalog_guest import esp_bytes, file_bytes
from session_accounts import (PRIMARY, SECONDARY, check_boot, check_owner, inject,
                              installed_primary, installer)


TOOLS = Path(__file__).resolve().parent
draft = runpy.run_path(str(TOOLS / "test-draft-recovery.py"))
clients = (("editor", "EDIT"), ("calendar", "CAL"))


def builds(work, image, sources, sdk):
    normal, before, after = {}, {}, {}
    for app, tag in clients:
        path = f"apps/{app}/{app}"
        source = sources / ("lumen-" + app)
        target = work / app
        target.mkdir()
        for name in ("Makefile", "VERSION", "GLYPH_VERSION"):
            shutil.copyfile(source / name, target / name)
        shutil.copytree(source / "src", target / "src")
        shutil.copytree(sdk, target / "toolkit")
        assert (target / "GLYPH_VERSION").read_bytes() == (sdk / "VERSION").read_bytes()
        for i, payload in enumerate((normal, before, after)):
            if i:
                shutil.copyfile(TOOLS / "draft-cut-probe.c", target / "src/cut.c")
            flags = (f' -DCLIENT=\\"{tag}\\" -DAFTER={i-1} -Wl,--wrap=rename,--wrap=fsync'
                     if i else "")
            subprocess.run([os.environ.get("MAKE", "make"), "-s", "-B", "-o", "toolkit/.ready",
                            "MUSL_CC=" + os.environ.get("MUSL_CC", "musl-gcc") + flags,
                            "component.elf"], check=True, cwd=target)
            subprocess.run([os.environ.get("STRIP", "strip"), "-o", app, "component.elf"],
                           cwd=target, check=True)
            payload[path] = (target / app).read_bytes()
            if not i and payload[path] != file_bytes(image, path):
                raise RuntimeError(f"{app}: local build does not match installed client")
    return normal, before, after


def interrupt(vm, after):
    draft["login"](vm, PRIMARY)
    boundary = "after directory sync" if after else "before rename"
    for app, tag in clients:
        draft["launch"](vm, app, tag)
        if tag == "EDIT":
            vm.keys("ctrl-a", ":one")
        else:
            vm.keys(":today", "ret")
            vm.expect("[CAL] saved ", 8)
            vm.expect("notes=1", 5)
            day = re.search(rb"\[CAL\] saved (\d{4}-\d\d-\d\d) notes=1", vm.log.read_bytes())
            today = date.fromisoformat(day[1].decode())
            vm.keys("right", ":one")
        vm.keys("ctrl-d")
        vm.expect(f"[{tag}] draft kept", 8)
        vm.keys(":two", "ctrl-d")
        vm.expect(f"[DRAFT-CUT] {tag} {boundary}", 10)
    vm.command("stop")
    return today


def recover(vm):
    draft["login"](vm, SECONDARY)
    for app, tag in clients:
        draft["launch"](vm, app, tag)
        draft["close"](vm, tag)
    draft["desktop"]["sign_out"](vm)
    draft["login"](vm, PRIMARY)
    for app, tag in clients:
        draft["launch"](vm, app, tag, offer=True)
        vm.keys("left", "ret")
        vm.expect(f"[{tag}] restored unsaved", 8)
        vm.keys("ctrl-s")
        if tag == "EDIT":
            vm.keys("ctrl-u")
            vm.line("copy.txt")
        vm.expect(f"[{tag}] saved ", 8)
        draft["close"](vm, tag)
    draft["flush"](vm)


def run(work, args, options):
    disk, image = work / "disk.raw", work / "root.ext2"
    esp = esp_bytes(disk)
    normal, before, after = builds(work, image, options.apps, options.sdk)

    def stopped(vm, label):
        check_boot(vm.log)
        vm.log.rename(work / (label + ".log"))
        installer["check_disk"](work, disk, 512, False, True)
        assert esp_bytes(disk) == esp
        assert file_bytes(image, f"home/{PRIMARY}/untitled.txt") == b"original\n"

    with installer["boot"](work, args, False) as vm:
        draft["login"](vm, PRIMARY)
        draft["launch"](vm, "term", "TERM")
        draft["desktop"]["provision"](vm)
        vm.line("echo original > untitled.txt")
        vm.line("exit")
        vm.expect("[TERM] exit", 10)
        draft["flush"](vm)
    stopped(vm, "baseline")
    shutil.copyfile(disk, work / "base.raw")
    for label, programs, text in (("before", before, "one"), ("after", after, "onetwo")):
        shutil.copyfile(work / "base.raw", disk)
        installer["check_disk"](work, disk, 512, False, True)
        inject(work, programs, executables=programs)
        with installer["boot"](work, args, False) as vm:
            today = interrupt(vm, label == "after")
        stopped(vm, label)
        notes = f"{today} today\n"
        assert file_bytes(image, f"home/{PRIMARY}/.calendar") == notes.encode()
        assert file_bytes(image, f"home/{PRIMARY}/copy.txt") is None
        folder = f"/home/{PRIMARY}/.lorica-drafts"
        check_owner(image, PRIMARY, folder, "directory")
        rows = subprocess.check_output(["debugfs", "-R", "ls -p " + folder, image], text=True)
        names = [s.split("/")[5] for s in rows.splitlines() if s.startswith("/") and "/100600/" in s]
        assert len(names) == 4 and sum(n.startswith(".stage-") for n in names) == (2 if label == "before" else 0)
        for name in names:
            check_owner(image, PRIMARY, folder + "/" + name)
        for prefix in ("e", "c"):
            slots = sorted(n[-1] for n in names if n.startswith(prefix + "-"))
            assert slots == (["1"] if label == "before" else ["0", "1"]), names
        # Change only the instrumented programs, not the checked records.
        inject(work, normal, executables=normal)
        with installer["boot"](work, args, False) as vm:
            recover(vm)
        stopped(vm, label + "-recovered")
        notes += f"{today + timedelta(days=1)} {text}\n"
        for name, expected in (("copy.txt", text), (".calendar", notes)):
            path = f"home/{PRIMARY}/{name}"
            check_owner(image, PRIMARY, "/" + path)
            assert file_bytes(image, path) == expected.encode()
            assert file_bytes(image, f"home/{SECONDARY}/{name}") is None
        print(f"PASS: {label} publication: both clients recovered {text!r}, original and ESP intact", flush=True)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("desktop", type=Path)
    cli.add_argument("--apps", required=True, type=Path)
    cli.add_argument("--sdk", required=True, type=Path)
    cli.add_argument("--captures", type=Path)
    cli.add_argument("--code", type=Path, default="/usr/share/OVMF/OVMF_CODE_4M.fd")
    cli.add_argument("--vars", type=Path, default="/usr/share/OVMF/OVMF_VARS_4M.fd")
    options = cli.parse_args()
    if options.captures:
        options.captures.mkdir(parents=True, exist_ok=False)
    with installed_primary(options.desktop, options.code, options.vars, desktop=True,
                           captures=options.captures) as (work, args):
        run(work, args, options)
