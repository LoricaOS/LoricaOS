#!/usr/bin/env python3
"""14.4A: authenticate local fixture packages on a disposable server install.

No network, host drive, production key or ESP writer. Use an independent
ephemeral signer, a one-package file:// catalog and recompile only this disk's
Herald. Never copy the signer into the guest or the source checkout.
"""
import argparse
import hashlib
import io
import os
from pathlib import Path
import subprocess
import tarfile

from catalog_guest import esp_bytes, file_bytes, herald
from desktop_packages import elf_for
from session_accounts import PRIMARY, PASSWORDS, check_boot, inject, installed_primary, installer


ROOT = Path(__file__).resolve().parents[1]
STATE = "etc/aegis/herald/transaction/state"
MARKER = "etc/aegis/update/pending"
DOCUMENT = "home/river/keep.txt"
RELEASE = ("etc/lorica-version", "etc/lorica-release", "etc/aegis/update/kernel-version",
           "etc/aegis/update/aegis.elf")
DB = "etc/aegis/herald/db"
OWNER = "etc/aegis/herald/owners/loricaos-release.list"
PENDING = b"pending-kernel\nschema=1\n"


def build_herald(work, keydir, extra_flags=""):
    cc = os.environ.get("STATIC_CC", "musl-gcc")
    subprocess.run([cc, "-O2", "-fno-pie", "-c", ROOT / "user/lib/libinstall/install_elevate.c",
                    "-o", work / "elevate.o"], check=True)
    subprocess.run([os.environ.get("MAKE", "make"), "-s", "-C", ROOT / "user/bin/herald",
                    f"CC={cc} {extra_flags}", f"KEYDIR={keydir}", f"OUT={work}/herald",
                    f"LIBELEVATE={work}/elevate.o", "-o", work / "elevate.o"], check=True)
    return (work / "herald").read_bytes()


def fixtures(work, original, different):
    # OpenSSL consumes the ephemeral signing key over stdin, not from disk.
    key = subprocess.check_output(["openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout"])
    point = subprocess.check_output(["openssl", "pkey", "-pubout", "-outform", "DER"], input=key)[-65:]
    assert len(point) == 65 and point[0] == 4
    (work / "trusted_key.h").write_text("static const unsigned char herald_trusted_key[65] = {" +
                                        ",".join(map(str, point)) + "};\n")

    def sign(data):
        path = work / "to-sign"
        path.write_bytes(data)
        return subprocess.check_output(["openssl", "dgst", "-sha256", "-sign", "/dev/stdin", path],
                                       input=key)

    files = {"bin/herald": build_herald(work, work)}
    for name, kernel, version, schema, profile in (
            ("schema", original, "2.0.1", "9", "both"),
            ("profile", original, "2.0.1", "1", "desktop"),
            ("older", original, "1.0.0", "1", "both"),
            ("changed", different, "2.0.1", "1", "server"),
            ("same", original, "2.0.1", "1", "both")):
        identity = "local-" + hashlib.sha256(kernel).hexdigest()[:16]
        payload = {
            "manifest": (f"id=loricaos-release\nname=Test\nversion={version}\nclass=system\n"
                         f"arch=x86_64\nupdate-schema={schema}\nupdate-profile={profile}\n").encode(),
            RELEASE[0]: f"{version}\n".encode(),
            RELEASE[1]: f"NAME=LoricaOS\nVERSION={version}\nKERNEL_VERSION={identity}\n".encode(),
            RELEASE[2]: f"{identity}\n".encode(), RELEASE[3]: kernel,
            MARKER: f"version={version}\nkernel={identity}\n".encode(),
        }
        buf = io.BytesIO()
        with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as archive:
            for path, data in payload.items():
                member = tarfile.TarInfo(path)
                member.size = len(data)
                archive.addfile(member, io.BytesIO(data))
        pkg = name + ".hpkg"
        files[pkg] = buf.getvalue()
        if name != "same":
            files[pkg + ".sig"] = sign(files[pkg])
    same = files.pop("same.hpkg")
    files["catalog/pool/same.hpkg"] = same
    index = (f"Package: loricaos-release\nVersion: 2.0.1\nArchitecture: x86_64\n"
             f"Filename: pool/same.hpkg\nSize: {len(same)}\nSHA256: {hashlib.sha256(same).hexdigest()}\n\n").encode()
    release = (f"Suite: stable\nSHA256:\n {hashlib.sha256(index).hexdigest()} {len(index)} "
               "main/binary-x86_64/Packages\n").encode()
    files["catalog/dists/stable/main/binary-x86_64/Packages"] = index
    files["catalog/dists/stable/Release"] = release
    files["catalog/dists/stable/Release.sig"] = sign(release)
    files["etc/herald/sources.list"] = b"file:///catalog stable main\n"
    return files


def run(work, args, other):
    disk, image = work / "disk.raw", work / "root.ext2"
    esp = esp_bytes(disk)

    def snapshot():
        return tuple(file_bytes(image, path) for path in (*RELEASE, DB, OWNER, STATE, MARKER))

    initial = snapshot()
    kernel = initial[3]
    if (initial[0] != b"2.0.0\n" or not kernel or kernel == other or
            not elf_for(other, "x86_64") or len(other) > 3 << 20 or
            initial[-2:] != (None, None) or len(esp) != 8 << 20):
        raise RuntimeError("expected a clean 2.0.0 installation and a different x86-64 test ELF")
    files = fixtures(work, kernel, other)
    inject(work, files, executables=("bin/herald",))

    def boot(label, actions):
        with installer["boot"](work, args, False) as vm:
            installer["sign_in"](vm, args, "vblk0", PASSWORDS[PRIMARY])
            vm.expect("~#", 8)
            for command, result in actions:
                if command == "lorica-update":
                    vm.line(command)
                    vm.expect("admin password:", 15)
                    vm.keys(":" + PASSWORDS[PRIMARY], "ret")
                    if label == "same":
                        vm.expect("admin password:", 30)
                        vm.keys(":" + PASSWORDS[PRIMARY], "ret")
                    vm.expect(result, 40)
                    vm.expect("~#", 8)
                elif command == "save":
                    vm.line("echo keep > keep.txt && sync && cat keep.txt")
                    vm.expect("\nkeep\r", 8)
                    vm.expect("~#", 8)
                else:
                    herald(vm, command, result)
            vm.line("sync && cat keep.txt")
            vm.expect("\nkeep\r", 8)
            vm.expect("~#", 8)
        check_boot(vm.log)
        vm.log.rename(work / (label + ".log"))
        installer["check_disk"](work, disk, 512, False, False)
        assert esp_bytes(disk) == esp, label
        assert file_bytes(image, DOCUMENT) == b"keep\n", label
        return snapshot()

    def verify_release(record, pkg, elf, pending):
        identity = "local-" + hashlib.sha256(elf).hexdigest()[:16]
        digest = hashlib.sha256(files[pkg]).hexdigest()
        assert record[:4] == (b"2.0.1\n", f"NAME=LoricaOS\nVERSION=2.0.1\nKERNEL_VERSION={identity}\n".encode(),
                              f"{identity}\n".encode(), elf)
        assert record[4] == f"loricaos-release\t2.0.1\t\t{digest}\n".encode()
        assert sorted(record[5].decode().splitlines()) == sorted((*RELEASE, MARKER))
        marker = f"version=2.0.1\nkernel={identity}\n".encode()
        assert record[-2:] == ((PENDING, marker) if pending else (None, None))

    refusal = "herald: incompatible release schema, profile, architecture or version"
    bad = [("install /" + name + ".hpkg", refusal) for name in ("schema", "profile", "older")]
    assert boot("refused", [("save", ""), *bad]) == initial
    print("PASS: refused schema, desktop-only package and downgrade before staging", flush=True)
    staged = boot("changed", [("install /changed.hpkg", "installed system package loricaos-release"),
                              ("lorica-update", "a different kernel requires new UEFI installation media")])
    verify_release(staged, "changed.hpkg", other, True)
    unknown = b"pending-kernel\nschema=99\n"
    inject(work, {STATE: unknown})
    before = snapshot()
    assert boot("unknown", [("recover rollback", "unsupported transaction; recovery stopped")]) == before
    assert file_bytes(image, STATE) == unknown
    inject(work, {STATE: PENDING})  # undo only this test's offline fault
    assert boot("rollback", [("recover rollback", "system update rollback")]) == initial
    print("PASS: different kernel refused, unknown transaction preserved, cold rollback exact", flush=True)
    updated = boot("same", [("sync", "synced 1 package"),
                            ("upgrade loricaos-release", "installed system package loricaos-release"),
                            ("lorica-update", "update complete; installed kernel unchanged")])
    verify_release(updated, "catalog/pool/same.hpkg", kernel, False)
    assert boot("reopen", []) == updated
    print("PASS: matching kernel finalized, cold sign-in, unchanged ESP and user bytes")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("server", type=Path)
    cli.add_argument("--other-kernel", type=Path, required=True)
    cli.add_argument("--code", type=Path, default="/usr/share/OVMF/OVMF_CODE_4M.fd")
    cli.add_argument("--vars", type=Path, default="/usr/share/OVMF/OVMF_VARS_4M.fd")
    cli.add_argument("--captures", type=Path)
    options = cli.parse_args()
    if options.captures:
        options.captures.mkdir(parents=True, exist_ok=False)
    with installed_primary(options.server, options.code, options.vars, captures=options.captures) as (work, args):
        run(work, args, options.other_kernel.read_bytes())
