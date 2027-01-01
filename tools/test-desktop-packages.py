#!/usr/bin/env python3
"""Offline regressions for the desktop release and catalog gates."""
from contextlib import redirect_stdout
from pathlib import Path
import io
import tarfile
import tempfile
import unittest
from unittest.mock import patch

import desktop_packages as dp
import sdk_package


class Packages(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.manifest = {"name": "Desktop shell", "id": "lumen-shell", "version": "1",
                         "class": "system", "arch": "x86_64", "depends": "lumen"}
        self.manifest["glyph"], self.manifest["lumen_proto_sha256"] = dp.sdk_identity()
        elf = b"\x7fELF\x02\x01" + bytes(12) + b"\x3e" + bytes(45)
        paths = b"/usr/share/fonts/LoricaSans-Regular.ttf\0/usr/share/fonts/LoricaMono-Regular.ttf\0"
        self.files = {
            "bin/lumen-shell": (0o755, elf + paths),
            "etc/aegis/caps.d/lumen-shell": (0o644, b"service"),
            "etc/vigil/services/lumen-shell/run": (0o644, b"/bin/lumen-shell\n"),
            "etc/vigil/services/lumen-shell/mode": (0o644, b"graphical\n"),
            "etc/vigil/services/lumen-shell/policy": (0o644, b"respawn"),
            "etc/vigil/services/lumen-shell/user": (0o644, b"root"),
        }

    def package(self):
        path = self.root / "lumen-shell.hpkg"
        manifest = "".join(f"{k}={v}\n" for k, v in self.manifest.items()).encode()
        with tarfile.open(path, "w", format=tarfile.USTAR_FORMAT) as archive:
            for name, (mode, data) in {"manifest": (0o644, manifest), **self.files}.items():
                info = tarfile.TarInfo(name)
                info.mode, info.size = mode, len(data)
                archive.addfile(info, io.BytesIO(data))
        return path

    def verify(self, pin=None):
        with redirect_stdout(io.StringIO()):
            return dp.collect([("lumen-shell", self.package(), "1", pin)], "x86_64")

    def test_preview_uses_its_own_complete_payload_lock(self):
        tools = self.root / "tools"
        (tools / "ci").mkdir(parents=True)
        (self.root / "VERSION").write_text("1\n")
        marker = self.root / "PRERELEASE"
        stable = tools / "components.list"
        stable.write_text(f"lumen-shell 0 {'0' * 64}\n")
        preview = tools / "ci/components.list"
        pin = dp.fingerprint(self.files)
        preview.write_text(f"lumen-shell 1 {pin}\n")
        with patch.object(dp, "TOOLS", tools), patch.object(dp, "LOCK", stable):
            with self.assertRaisesRegex(ValueError, "prerelease"):
                list(dp.preview(self.root))
            marker.write_text("alpha.1\n")
            self.assertEqual(list(dp.preview(self.root)), [
                ("lumen-shell", self.root / "lumen-shell.hpkg", "1", pin),
                ("desktop", self.root / "desktop_1_x86_64.hpkg", "1", None)])
            self.package()
            preview.write_text(f"lumen-shell 1 {'0' * 64}\n")
            with self.assertRaisesRegex(ValueError, "FINGERPRINT MISMATCH"):
                dp.collect(dp.preview(self.root), "x86_64")
            preview.write_text(stable.read_text())
            with self.assertRaisesRegex(ValueError, "preview version"):
                list(dp.preview(self.root))
            preview.write_text(f"lumen 1 {pin}\n")
            with self.assertRaisesRegex(ValueError, "inventory"):
                list(dp.preview(self.root))

    def test_manifest_checked_even_when_payload_pin_matches(self):
        pin = dp.fingerprint(self.files)
        self.verify(pin)
        for key, bad in (("arch", "arm64"), ("id", "lumen"), ("class", "app"), ("version", "2")):
            with self.subTest(key=key), patch.dict(self.manifest, {key: bad}):
                with self.assertRaisesRegex(ValueError, "manifest"):
                    self.verify(pin)

    def test_release_compatibility(self):
        meta = dict(self.manifest, id="loricaos-release") | {"update-schema": "1", "update-profile": "both"}
        self.assertTrue(dp.release_manifest(meta, "1"))
        for field in ("arch", "update-schema", "update-profile"):
            with self.subTest(field=field):
                self.assertFalse(dp.release_manifest(meta | {field: "unknown"}, "1"))
                self.assertFalse(dp.release_manifest({k: v for k, v in meta.items() if k != field}, "1"))
        for version in ("1.2-dev", "1..2", "1." + "9"*20):
            self.assertFalse(dp.release_manifest(meta | {"version": version}, version))

    def test_sdk_identity_even_with_matching_payload(self):
        for field in ("glyph", "lumen_proto_sha256"):
            with self.subTest(field=field), patch.dict(self.manifest):
                del self.manifest[field]
                with self.assertRaisesRegex(ValueError, "protocol"):
                    self.verify(dp.fingerprint(self.files))
                self.manifest[field] = "1.2.3"
                with self.assertRaisesRegex(ValueError, "protocol"):
                    self.verify(dp.fingerprint(self.files))

    def test_elf_not_just_declared_architecture(self):
        path = "bin/lumen-shell"
        mode, elf = self.files[path]
        for wrong in ((mode, elf[:18] + b"\xb7" + elf[19:]), (0o644, elf), (mode, b"not ELF")):
            with self.subTest(wrong=wrong), patch.dict(self.files, {path: wrong}):
                with self.assertRaisesRegex(ValueError, "ELF"):
                    self.verify()

    def test_desktop_fonts(self):
        mode, elf = self.files["bin/lumen-shell"]
        fonts = {"usr/share/fonts/" + name: (0o644, (dp.TOOLS.parent / "assets" / name).read_bytes())
                 for name in ("LoricaSans-Regular.ttf", "LoricaMono-Regular.ttf")}
        meta = dict(self.manifest, id="lumen", depends="")
        files = {"bin/lumen": (mode, elf), "etc/aegis/caps.d/lumen": (0o644, b"service"),
                 "usr/share/logo.raw": (0o644, b"logo"), "usr/share/wallpaper.png": (0o644, b"png"),
                 "usr/share/dawn.png": (0o644, b"day"), "usr/share/ridge.png": (0o644, b"ridge"), **fonts}
        dp.validate("lumen", "1", "x86_64", meta, files)
        for name in ("wallpaper.png", "dawn.png", "ridge.png"):
            with self.subTest(name=name), patch.dict(files):
                del files["usr/share/" + name]
                with self.assertRaisesRegex(ValueError, "missing"):
                    dp.validate("lumen", "1", "x86_64", meta, files)
        for path in fonts:
            with self.subTest(path=path), patch.dict(files):
                del files[path]
                with self.assertRaisesRegex(ValueError, "missing"):
                    dp.validate("lumen", "1", "x86_64", meta, files)
                files[path] = (0o644, b"wrong font")
                with self.assertRaisesRegex(ValueError, "differs"):
                    dp.validate("lumen", "1", "x86_64", meta, files)
        alias = "usr/share/fonts/alias.ttf"
        files[alias] = next(iter(fonts.values()))
        with self.assertRaisesRegex(ValueError, "unexpected desktop font"):
            dp.validate("lumen", "1", "x86_64", meta, files)
        with patch.dict(self.files, fonts), self.assertRaisesRegex(ValueError, "unexpected desktop font"):
            self.verify()
        for bad in (elf[:64], elf.replace(b"/usr/share/fonts/LoricaMono-Regular.ttf\0", b""),
                    elf + b"/" + alias.encode() + b"\0"):
            with patch.dict(self.files, {"bin/lumen-shell": (mode, bad)}):
                with self.assertRaisesRegex(ValueError, "compiled font path"):
                    self.verify()

    def test_sdk_fixture_only_accepts_the_unprivileged_app(self):
        self.manifest = {"id": "milestone", "name": "Milestone", "exec": "milestone",
                         "version": "1.0.0", "depends": "lumen", "arch": "x86_64"}
        exe, ini = "apps/milestone/milestone", "apps/milestone/app.ini"
        self.files = {exe: self.files["bin/lumen-shell"],
                      ini: (0o644, b"name=Milestone\nexec=milestone\n")}
        self.assertEqual(sdk_package.check(self.package().read_bytes()), self.files)
        for edits in ({"class": "system"}, {"caps": "IPC"}, {"arch": "arm64"}, {"exec": "other"}):
            with self.subTest(edits=edits), patch.dict(self.manifest, edits):
                with self.assertRaisesRegex(ValueError, "manifest"):
                    sdk_package.check(self.package().read_bytes())
        mode, elf = self.files[exe]
        for edits in ({exe: (mode, elf[:18] + b"\xb7" + elf[19:])},
                      {exe: (0o644, elf)}, {ini: (0o644, b"exec=other")},
                      {"etc/aegis/caps.d/milestone": (0o644, b"service\n")}):
            with self.subTest(edits=edits), patch.dict(self.files, edits):
                with self.assertRaises(ValueError):
                    sdk_package.check(self.package().read_bytes())

    def test_service_and_binary_are_required(self):
        for path in list(self.files):
            with self.subTest(path=path), patch.dict(self.files):
                del self.files[path]
                with self.assertRaisesRegex(ValueError, "missing"):
                    self.verify()
        self.files["etc/vigil/services/lumen-shell/run"] = (0o644, b"/bin/other")
        with self.assertRaisesRegex(ValueError, "Vigil"):
            self.verify()

    def test_no_shadowed_payload_or_ownership_metadata(self):
        package = ("lumen-shell", self.package(), "1", None)
        with redirect_stdout(io.StringIO()), self.assertRaisesRegex(ValueError, "duplicate owner"):
            dp.collect([package, package], "x86_64")
        for path in ("etc/aegis/herald/db", "apps/ipconfig/app.ini", "bin/netprofile",
                     "etc/aegis/network-525400123456.conf", "etc/aegis/caps.d/netprofile",
                     "etc/aegis/caps.d/ipconfig"):
            with self.subTest(path=path), patch.dict(self.files, {path: (0o644, b"not package data")}):
                with self.assertRaisesRegex(ValueError, "image-managed"):
                    self.verify()

    def test_never_replace_catalog_version(self):
        path = self.package()
        pool = self.root / "pool/l/lumen-shell"
        pool.mkdir(parents=True)
        slot = pool / "lumen-shell_1_x86_64.hpkg"
        slot.write_bytes(path.read_bytes())
        dp.check_slots(self.root, self.root)
        slot.write_bytes(b"other build")
        with self.assertRaisesRegex(ValueError, "new version"):
            dp.check_slots(self.root, self.root)

    def test_dependency_budget_and_extras(self):
        lock = self.root / "components.list"
        row = "lumen 1 " + "a"*64 + "\n"
        with patch.object(dp, "LOCK", lock), patch.object(dp, "TOOLS", self.root):
            lock.write_text(row)
            (self.root / "catalog-extras.list").write_text("lumen\n")
            with self.assertRaisesRegex(ValueError, "duplicate"):
                dp.inventory(True)
            lock.write_text("".join(row.replace("lumen", f"lumen-{i}") for i in range(40)))
            with self.assertRaisesRegex(ValueError, "255 bytes"):
                dp.inventory()


if __name__ == "__main__":
    unittest.main()
