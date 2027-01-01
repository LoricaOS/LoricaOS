#!/usr/bin/env python3
"""14.4E: replay paired boot/root publication using scratch files only.

The trusted inputs for this test are two reviewed local ISO checksums.
Never mount a disk, modify an input, select a firmware entry or sign data.
The temporary reference models old-or-new replacement, NOT FAT durability.
"""
import argparse
from dataclasses import dataclass
import hashlib
from pathlib import Path
import runpy
import subprocess
import tempfile
from unittest import TestCase

from catalog_guest import compare_desktop, database, file_bytes
from desktop_packages import fields
from install_media import read_modules


TOOLS = Path(__file__).resolve().parent
assets = runpy.run_path(str(TOOLS / "test-boot-assets.py"))
release = runpy.run_path(str(TOOLS / "check-release.py"))
policy = runpy.run_path(str(TOOLS / "test-update-policy.py"))
DB = "etc/aegis/herald/db"


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


@dataclass(frozen=True)
class Generation:
    profile: str
    kernel: str
    esp: str
    root: str
    packages: str

    def matches(self, directory):
        # The package record is inside the root, not a second editable DB.
        # Check the bytes again on every reopen, not only at staging time.
        esp, root = directory / "esp", directory / "root"
        return (esp.is_file() and root.is_file() and digest(esp) == self.esp
                and digest(root) == self.root
                and release["sha"](file_bytes(root, DB)) == self.packages)


def extract(iso, profile, recovery, directory):
    if not iso.is_file():
        raise ValueError("expected a regular local development ISO")
    release["checksum"](iso, (iso.parent / "SHA256SUMS").read_text())
    directory.mkdir()
    kernel = directory / "aegis.elf"
    module = directory / "module"
    subprocess.run(["xorriso", "-osirrox", "on", "-indev", iso.resolve(),
                    "-extract", "/boot/aegis.elf", kernel, "-extract", "/boot/esp.img", module,
                    "-extract", "/boot/rootfs.img", directory / "live"],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    esp, root = directory / "esp", directory / "root"
    _, boot, template = read_modules(directory / "live", module)
    esp.write_bytes(boot)
    root.write_bytes(template)
    assets["inspect"](esp, profile, kernel, recovery)
    subprocess.run(["e2fsck", "-fn", root], check=True, stdout=subprocess.DEVNULL)
    identity = fields(file_bytes(root, "etc/lorica-release"))
    version = identity["VERSION"]
    if (identity["NAME"] != "LoricaOS" or identity["KERNEL_VERSION"] != "local-" + digest(kernel)[:16]
            or file_bytes(root, "etc/lorica-version") != (version + "\n").encode()
            or file_bytes(root, "etc/aegis/update/kernel-version") != (identity["KERNEL_VERSION"] + "\n").encode()
            or file_bytes(root, "etc/aegis/update/aegis.elf") != kernel.read_bytes()
            or file_bytes(root, "etc/aegis/update/pending") is not None
            or file_bytes(root, "etc/aegis/herald/transaction/state") is not None
            or file_bytes(root, "etc/aegis/autologin") is not None):
        raise ValueError("wrong kernel, release or unfinished installation template")
    records = database(root)
    if records["loricaos-release"] != f"loricaos-release\t{version}\t\tbuilt-in":
        raise ValueError("unexpected release package")
    if profile == "desktop":
        compare_desktop(directory, iso, root)
    elif (len(records) != 1 or file_bytes(root, "bin/bastion") is not None
          or file_bytes(root, "bin/lumen") is not None):
        raise ValueError("expected server package set")
    return Generation(profile, digest(kernel), digest(esp), digest(root), release["sha"](file_bytes(root, DB)))


def replay(work, old, new):
    """Only paths below a private TemporaryDirectory are writable here."""
    test = TestCase()
    records = {"old": old, "new": new}
    ref = work / "reference"
    ref.write_text("old")
    candidate = work / "new"
    candidate.mkdir()

    def reopen():
        name = ref.read_text()
        test.assertTrue(records[name].matches(work / name))
        return name

    def publish(name):
        if not records[name].matches(work / name):
            raise ValueError("incomplete or mixed generation")
        temp = work / "reference.tmp"
        temp.write_text(name)
        temp.replace(ref)

    def rejected():
        with test.assertRaises(ValueError):
            publish("new")
        test.assertEqual(reopen(), "old")

    # Try the real bytes in both staging orders. The two images may have
    # identical ESPs on a userspace-only update; identical is not a fault.
    required = policy["REQUIRED"][new.profile]
    previous = None
    for generation, order in enumerate((("esp", "root"), ("root", "esp")), start=2):
        for member in order:
            (candidate / member).unlink(missing_ok=True)
        rejected()
        for member in order:
            data = (work / "source" / member).read_bytes()
            path = candidate / member
            for _ in range(2):
                path.write_bytes(data[:len(data)//2])
                rejected()
                if getattr(old, member) != getattr(new, member):
                    path.write_bytes((work / "old" / member).read_bytes())
                    rejected()
                path.write_bytes(data)
                test.assertEqual(reopen(), "old")
                if member == order[0]:
                    rejected()
        for _ in range(2):
            publish("new")
            test.assertEqual(reopen(), "new")
        # Host-only trial state. A fresh reference must never select a
        # partially restored root, even when fallback is replayed.
        first = policy["Trial"](new.profile, generation).boot()
        if previous:
            with test.assertRaises(ValueError):
                first.confirm(previous, required)
        previous = first
        second = first.boot()
        with test.assertRaises(ValueError):
            second.confirm(first, required)
        test.assertTrue(second.boot().reverted)
        for _ in range(2):
            publish("old")
            test.assertEqual(reopen(), "old")
    publish("new")
    fresh = policy["Trial"](new.profile, generation + 1).boot()
    with test.assertRaises(ValueError):
        fresh.confirm(previous, required)
    confirmed = fresh.confirm(fresh, required)
    test.assertEqual(confirmed.boot(), confirmed)
    test.assertEqual(reopen(), "new")
    test.assertTrue(old.matches(work / "old"))


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("old", type=Path)
    cli.add_argument("new", type=Path)
    cli.add_argument("--profile", choices=policy["PROFILES"], required=True)
    cli.add_argument("--recovery", type=Path, required=True)
    cli.add_argument("--same-kernel", action="store_true", help="require different packages, identical ESP")
    args = cli.parse_args()
    if not __debug__:
        cli.error("run without -O: catalog assertions are required")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        old = extract(args.old, args.profile, args.recovery, work / "old")
        new = extract(args.new, args.profile, args.recovery, work / "source")
        if old.root == new.root or (old.kernel == new.kernel) != args.same_kernel:
            cli.error("expected distinct roots and the declared kernel relationship")
        if args.same_kernel and (old.esp != new.esp or old.packages == new.packages):
            cli.error("same-kernel control needs an unchanged ESP and changed package set")
        print("old:", old)
        print("new:", new)
        replay(work, old, new)
    print(f"PASS: {args.profile} paired templates, both orders, partial writes, replay, fallback and confirmation")


if __name__ == "__main__":
    main()
