#!/usr/bin/env python3
"""Interrupt Herald on a throwaway UEFI installation at flushed syscall boundaries.

No signed packages, network, host disk, ESP writes or boot policy changes.
The pending release is a stopped-disk fixture, not an authenticated upgrade.
"""
import argparse
from pathlib import Path
import runpy
import shutil
import subprocess

from catalog_guest import esp_bytes, file_bytes, herald
from session_accounts import inject, installed_primary, installer, check_boot, PRIMARY, PASSWORDS


TOOLS = Path(__file__).resolve().parent
compat = runpy.run_path(str(TOOLS / "test-update-compat.py"))
DB, STATE, MARKER, DOCUMENT = (compat[k] for k in ("DB", "STATE", "MARKER", "DOCUMENT"))
TXN = STATE.removesuffix("/state")
RETIRED = TXN + ".retired"
CUT = "etc/aegis/herald/cut"
OWNER = "etc/aegis/herald/owners/trial.list"
FILES = ("bin/first", "bin/second")
PHASE = {"delete": b"applying", "restore": b"applying", "prepared": b"prepared",
         "committed": b"committed", "unmarked": b"committed", "cleanup": None}


def run(work, args):
    disk, image = work / "disk.raw", work / "root.ext2"
    original = work / "original.raw"
    esp = esp_bytes(disk)
    db = file_bytes(image, DB)
    release = {p: file_bytes(image, p) for p in compat["RELEASE"]}
    assert db == b"loricaos-release\t2.0.0\t\tbuilt-in\n" and all(release.values())
    assert all(file_bytes(image, p) is None for p in (*FILES, OWNER, STATE, MARKER, CUT))
    probe = compat["build_herald"](work, TOOLS / "herald-keys",
                                   "-I. -Wl,--wrap=rename,--wrap=unlink ../../../tools/herald-cut-probe.c")
    inject(work, {"bin/herald": probe}, executables=("bin/herald",))

    def login(vm):
        installer["sign_in"](vm, args, "vblk0", PASSWORDS[PRIMARY])
        vm.expect("~#", 10)

    def stopped(vm, label):
        check_boot(vm.log)
        vm.log.rename(work / (label + ".log"))
        installer["check_disk"](work, disk, 512, False, False)
        assert esp_bytes(disk) == esp, label
        assert file_bytes(image, DOCUMENT) == b"keep\n", label
        assert all(file_bytes(image, p) == data for p, data in release.items()), label

    with installer["boot"](work, args, False) as vm:
        login(vm)
        vm.line("echo keep > keep.txt && sync && cat keep.txt")
        vm.expect("\nkeep\r", 10)
    stopped(vm, "baseline")
    shutil.copyfile(disk, original)

    old = {DB: db, OWNER: None, FILES[0]: None, FILES[1]: None}
    trial = {DB: db + b"trial\t1\t\tfixture\n", OWNER: b"bin/first\nbin/second\n",
             FILES[0]: b"one", FILES[1]: b"two"}
    journal = ("R\t" + DB + "\n" + "".join("N\t" + p + "\n" for p in (*FILES, OWNER, MARKER))).encode()
    # The leading entries could restore the DB and delete both files.
    # The last entry must prevent *all* live writes, not just cleanup.
    for label, suffix in (("partial", b"N\tbin/missing"), ("missing", b"R\tbin/missing\n")):
        shutil.copyfile(original, disk)
        installer["check_disk"](work, disk, 512, False, False)
        payload = {**trial, STATE: b"applying\nschema=1\n", MARKER: b"pending\n",
                   TXN + "/journal": journal + suffix, TXN + "/backup/" + DB: db}
        inject(work, payload)
        with installer["boot"](work, args, False) as vm:
            login(vm)
            herald(vm, "remove absent", "unsupported transaction; recovery stopped")
            vm.line("sync && cat keep.txt")
            vm.expect("\nkeep\r", 10)
        stopped(vm, label)
        assert all(file_bytes(image, p) == data for p, data in payload.items()), label
        print(f"PASS: {label} journal refused before restoring any prefix", flush=True)

    for cut, phase in PHASE.items():
        shutil.copyfile(original, disk)
        installer["check_disk"](work, disk, 512, False, False)
        finalize = cut in ("committed", "unmarked")
        pending = cut == "restore" or finalize
        payload = {**trial, CUT: cut.encode()}
        if pending:
            payload.update({STATE: compat["PENDING"], MARKER: b"pending\n",
                            TXN + "/journal": journal, TXN + "/backup/" + DB: db})
        inject(work, payload)
        with installer["boot"](work, args, False) as vm:
            login(vm)
            command = "herald recover rollback" if pending else "herald remove trial"
            vm.line("lorica-update" if finalize else command)
            for _ in range(2 if finalize else 1):
                vm.expect("admin password:", 25)
                vm.keys(":" + PASSWORDS[PRIMARY], "ret")
            vm.expect("[HERALD-CUT] synced " + cut + "\r", 30)
            vm.command("stop")
        stopped(vm, cut)
        expected = None if phase is None else phase + b"\nschema=1\n"
        assert file_bytes(image, STATE) == expected, cut
        interrupted = dict(trial)
        if cut == "delete":
            interrupted[FILES[0]] = None
            assert file_bytes(image, TXN + "/journal") == b"R\tbin/first\n"
            assert file_bytes(image, TXN + "/backup/bin/first") == trial[FILES[0]]
        if cut == "restore":
            interrupted[DB] = db
            assert file_bytes(image, TXN + "/backup/" + DB) == db
        if cut == "cleanup":
            interrupted = old
        assert all(file_bytes(image, p) == data for p, data in interrupted.items()), cut
        assert file_bytes(image, MARKER) == (b"pending\n" if pending and cut != "unmarked" else None)
        assert file_bytes(image, CUT) is None
        with installer["boot"](work, args, False) as vm:
            login(vm)
            for _ in range(2):
                # A known-absent removal enters recovery, then refuses its own
                # operation. An unknown transaction never reaches that point.
                herald(vm, "remove absent", "herald: absent is not installed")
            vm.line("sync && cat keep.txt")
            vm.expect("\nkeep\r", 10)
        stopped(vm, cut + "-recovered")
        final = old if cut in ("restore", "cleanup") else trial
        assert all(file_bytes(image, p) == data for p, data in final.items()), cut
        assert file_bytes(image, MARKER) is None
        for path in (TXN, RETIRED):
            info = subprocess.check_output(["debugfs", "-R", "stat /" + path, image],
                                           stderr=subprocess.STDOUT)
            assert b"File not found" in info, (cut, info)
        print(f"PASS: {cut}, cold sign-in, repeated recovery, exact package, user and ESP bytes", flush=True)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("server", type=Path)
    cli.add_argument("--code", type=Path, default="/usr/share/OVMF/OVMF_CODE_4M.fd")
    cli.add_argument("--vars", type=Path, default="/usr/share/OVMF/OVMF_VARS_4M.fd")
    cli.add_argument("--captures", type=Path)
    options = cli.parse_args()
    if options.captures:
        options.captures.mkdir(parents=True, exist_ok=False)
    with installed_primary(options.server, options.code, options.vars, captures=options.captures) as (work, args):
        run(work, args)
