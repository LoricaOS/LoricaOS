#!/usr/bin/env python3
"""Exercise check-release.py without fetching, mounting or publishing anything."""
import hashlib
import io
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest
import zlib

from desktop_packages import FONTS, TOOLS, fingerprint


def sha(data):
    return hashlib.sha256(data).hexdigest()


class Release(unittest.TestCase):
    def test_media_and_catalog(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        work = Path(tmp.name)

        def write(path, data):
            target = work / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data.encode() if isinstance(data, str) else data)

        def run(*args):
            result = subprocess.run(args, cwd=work, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr.decode(errors="replace"))
            return result.stdout

        (work / "tools").mkdir()
        for name in ("check-release.py", "desktop_packages.py", "catalog_guest.py",
                     "install_media.py", "packed_disk.py"):
            shutil.copyfile(TOOLS / name, work / "tools" / name)
        write("VERSION", "2\n")
        write("KERNEL_VERSION", "1\n")
        write("GLYPH_VERSION", "2\n")
        wire = b"#define LUMEN_VERSION 2u\n"
        write("user/lib/glyph/lumen_proto.h", wire)
        write("COREUTILS_VERSION", "1\n")
        write("tools/coreutils.sha256", f"{sha(b'base')}  coreutils-1.hpkg\n")
        write("tools/limine/VERSION", f"v1 {sha(b'limine')}\n")
        write("tools/limine-x86/VERSION", f"v1 {sha(b'source')}\n")
        elf = b"\x7fELF\x02\x01" + bytes(12) + b"\x3e" + bytes(45)
        write("tools/kernel.sha256", f"1 aegis.elf {sha(elf)}\n")
        write("iso/boot/aegis.elf", elf)
        # A temporary test signer. Only its public point goes into the ISO.
        run("openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", "test.key")
        point = run("openssl", "ec", "-in", "test.key", "-pubout", "-outform", "DER")[-65:]
        write("tools/herald-keys/trusted_key.h", ",".join(f"0x{x:02x}" for x in point))
        write("rootfs/bin/herald", point)
        write("rootfs/etc/herald/sources.list", "https://example.invalid stable main\n")
        write("rootfs/etc/motd", "LoricaOS 2\n")
        write("rootfs/etc/banner", "LoricaOS\n")
        release = {"etc/lorica-version": b"2\n",
                   "etc/lorica-release": b"NAME=LoricaOS\nVERSION=2\nKERNEL_VERSION=1\n",
                   "etc/aegis/update/kernel-version": b"1\n", "etc/aegis/update/aegis.elf": elf}
        for path, data in release.items():
            write("rootfs/" + path, data)
        db = "loricaos-release\t2\t\tbuilt-in\n"
        index = ""

        def package(name, files, deps=""):
            nonlocal index
            path = f"pool/{name[0]}/{name}/{name}_2_x86_64.hpkg"
            meta = f"id={name}\nname=Test\nversion=2\nclass=system\narch=x86_64\ndepends={deps}\n"
            if name == "loricaos-release":
                meta += "update-schema=1\nupdate-profile=both\n"
            if name == "lumen":
                meta += f"glyph=2\nlumen_proto_sha256={sha(wire)}\n"
            buf = io.BytesIO()
            with tarfile.open(fileobj=buf, mode="w") as tar:
                for filename, data in {"manifest": meta.encode(), **files}.items():
                    info = tarfile.TarInfo(filename)
                    info.mode = 0o755 if data.startswith(b"\x7fELF") else 0o644
                    info.size = len(data)
                    tar.addfile(info, io.BytesIO(data))
            data = buf.getvalue()
            write(path, data)
            index += (f"Package: {name}\nVersion: 2\nArchitecture: x86_64\nDepends: {deps}\n"
                      f"Filename: {path}\nSize: {len(data)}\nSHA256: {sha(data)}\n\n")
            return f"{name}\t2\t\t{sha(data)}\n"

        package("loricaos-release", {**release, "etc/aegis/update/pending": b"version=2\nkernel=1\n"})
        paths = b"".join(b"/usr/share/fonts/" + font.encode() + b"\0" for font in FONTS)
        files = {"bin/lumen": elf + paths, "etc/aegis/caps.d/lumen": b"service",
                 "usr/share/logo.raw": b"x", "usr/share/wallpaper.png": b"x",
                 "usr/share/dawn.png": b"day", "usr/share/ridge.png": b"ridge"}
        for font in FONTS:
            data = (TOOLS.parent / "assets" / font).read_bytes()
            write("assets/" + font, data)
            files["usr/share/fonts/" + font] = data
        pin = fingerprint({f: (None, data) for f, data in files.items()})
        write("tools/components.list", f"lumen 2 {pin}\n")
        desktop = package("lumen", files) + package("desktop", {}, "lumen")
        package_path = "main/binary-x86_64/Packages"
        write("dists/stable/" + package_path, index)
        write("dists/stable/Release", "Suite: stable\nArchitectures: x86_64\nComponents: main\n"
              f"SHA256:\n {sha(index.encode())} {len(index)} {package_path}\n")
        run("openssl", "dgst", "-sha256", "-sign", "test.key", "-out", "dists/stable/Release.sig",
            "dists/stable/Release")
        run("mformat", "-i", "fat", "-C", "-T", "16384", "-c", "1", "::")
        run("mmd", "-i", "fat", "::boot")
        write("slot", elf.ljust(3 << 20, b"\0"))
        for slot in ("aegis.elf", "aegis.old"):
            run("mcopy", "-i", "fat", "slot", "::boot/" + slot)
        fat = (work / "fat").read_bytes()
        optical = "iso/boot/limine/uefi-boot.img"
        (work / optical).parent.mkdir()
        run("mformat", "-C", "-i", optical, "-T", "2048", "-h", "16", "-s", "63", "-c", "1", "::")
        run("mmd", "-i", optical, "::EFI", "::EFI/BOOT")
        for loader in ("BOOTX64.EFI", "BOOTIA32.EFI"):
            path = "iso/EFI/BOOT/" + loader
            write(path, loader.encode())
            run("mcopy", "-i", optical, path, "::EFI/BOOT/")

        def image(profile, extra_block=False):
            with tempfile.TemporaryDirectory(dir=work) as folder:
                disk = Path(folder) / "root.ext2"
                run("mke2fs", "-q", "-t", "ext2", "-b", "4096", "-E", "resize=536870912",
                    "-d", "rootfs", disk, "8M")
                root = disk.read_bytes()
            write("iso/boot/rootfs.img", root)
            blocks = len(root) // 4096
            prefix = struct.pack("<8s11I", b"LORINST3", blocks, *([0] * 9), blocks + extra_block)
            header = prefix + hashlib.sha256(prefix + fat + root).digest()
            packed = zlib.compress(fat + root)
            write("iso/boot/esp.img", header.ljust(512, b"\0") + packed + bytes(-len(packed) % 512))
            name = f"loricaos-{profile}-2.iso"
            (work / name).unlink(missing_ok=True)
            run("xorriso", "-as", "mkisofs", "-quiet", "-o", name, "iso")
            return f"{sha((work / name).read_bytes())}  {name}\n"

        write("rootfs/etc/aegis/herald/db", db)
        server_sum = image("server")
        for path, data in files.items():
            write("rootfs/" + path, data)
        write("rootfs/apps/ipconfig/ipconfig", elf + paths)
        write("rootfs/etc/aegis/herald/db", db + desktop)
        write("rootfs/etc/aegis/herald/owners/lumen.list", "\n".join(files) + "\n")
        write("rootfs/etc/aegis/herald/owners/desktop.list", "")
        write("sums", server_sum + image("desktop"))
        write("rootfs/etc/motd", "LoricaOS __LORICA_VERSION__\n")
        cmd = [sys.executable, "tools/check-release.py", "--desktop", "loricaos-desktop-2.iso",
               "--server", "loricaos-server-2.iso", "--catalog", ".", "--sums", "sums"]
        self.assertIn(b"agree", run(*cmd))
        write("libglyph.a", paths)
        with tarfile.open(work / "sdk.tar.gz", "w:gz") as tar:
            tar.add(work / "GLYPH_VERSION", "glyph-2/VERSION")
            tar.add(work / "user/lib/glyph/lumen_proto.h", "glyph-2/include/lumen_proto.h")
            tar.add(work / "libglyph.a", "glyph-2/lib/libglyph.a")
        run(*cmd, "--sdk", "sdk.tar.gz", "--manifest", "distribution.json")
        report = json.loads((work / "distribution.json").read_text())
        self.assertEqual(report["mode"], "signed-catalog")
        self.assertEqual(report["packages"]["lumen"]["payload_sha256"], pin)
        self.assertEqual(report["aegis"]["sha256"], sha(elf))
        self.assertEqual(report["glyph"]["lumen_proto_sha256"], sha(wire))
        self.assertEqual(report["glyph"]["lumen_protocol"], 2)
        self.assertEqual(report["build_pins"]["coreutils"]["sha256"], sha(b"base"))
        self.assertEqual(report["build_pins"]["limine"]["source_sha256"], sha(b"source"))
        for name, dest in (("lumen", "lumen.hpkg"), ("desktop", "desktop_2_x86_64.hpkg")):
            shutil.copyfile(work / f"pool/{name[0]}/{name}/{name}_2_x86_64.hpkg", work / dest)
        local = [*cmd[:6], "--sums", "sums", "--rehearsal-packages", ".", "--sdk", "sdk.tar.gz"]
        run(*local, "--manifest", "rehearsal.json")
        report = json.loads((work / "rehearsal.json").read_text())
        self.assertEqual(report["mode"], "unsigned-rehearsal")
        self.assertNotIn("loricaos-release", report["packages"])
        # Different archive, same manifest and payload. The DB must still bind the bytes.
        with (work / "lumen.hpkg").open("ab") as out:
            out.write(bytes(512))
        result = subprocess.run([*local, "--manifest", "bad.json"], cwd=work, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b"archive differs", result.stderr)
        self.assertFalse((work / "bad.json").exists())
        # An unowned alias leaves the package fingerprint and DB untouched.
        alias = "rootfs/usr/share/fonts/alias.ttf"
        write(alias, files["usr/share/fonts/" + FONTS[0]])
        write("sums", server_sum + image("desktop"))
        result = subprocess.run(cmd, cwd=work, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("unexpected desktop font directory contents", result.stderr)
        (work / alias).unlink()
        write("sums", server_sum + image("desktop"))
        for path, message in [("sums", "checksum"), ("VERSION", "distribution filename"),
                              ("KERNEL_VERSION", "live + template: kernel"),
                              ("rootfs/etc/motd", "login banner"),
                              ("rootfs/etc/banner", "login banner"),
                              ("user/lib/glyph/lumen_proto.h", "protocol differs"),
                              ("dists/stable/Release.sig", "signature failed"),
                              ("dists/stable/" + package_path, "unverified index"),
                              ("pool/l/lumen/lumen_2_x86_64.hpkg", "pool mismatch")]:
            with self.subTest(path=path):
                original = (work / path).read_bytes()
                write(path, b"9" + original)
                result = subprocess.run(cmd, cwd=work, capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(message, result.stderr)
                write(path, original)
        # A correct outer checksum must not excuse inconsistent boot paths.
        write("iso/EFI/BOOT/BOOTIA32.EFI", b"wrong loader")
        write("sums", server_sum + image("desktop"))
        result = subprocess.run(cmd, cwd=work, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("optical BOOTIA32.EFI differs", result.stderr)
        write("iso/EFI/BOOT/BOOTIA32.EFI", b"BOOTIA32.EFI")
        # A valid stream and digest cannot excuse incompatible live geometry.
        write("sums", server_sum + image("desktop", extra_block=True))
        result = subprocess.run(cmd, cwd=work, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("live and installation root sizes differ", result.stderr)
        # Even matching outer checksums and package DB records must not
        # excuse a changed file inside the ISO.
        write("rootfs/usr/share/logo.raw", b"replacement")
        write("sums", server_sum + image("desktop"))
        result = subprocess.run(cmd, cwd=work, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("live + template: 1/1 version or payload mismatches", result.stderr)


if __name__ == "__main__":
    unittest.main()
