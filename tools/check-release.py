#!/usr/bin/env python3
"""Cross-check two x86-64 ISOs and a staged Herald tree or a full rehearsal.

Use a reviewed SHA256SUMS and a separate, clean copy of the OS release tree.
Rehearsals compare against unsigned local archives, never the release lock.
Does not sign, fetch, publish or change pins.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tarfile
import tempfile
import zlib

from catalog_guest import file_bytes
from desktop_packages import (FONTS, TOOLS, check_font_paths, fields, fingerprint, inventory,
                              read_package, rehearsal, release_manifest, sdk_identity, validate)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def checksum(path, sums):
    matches = [line.split()[0] for line in sums.splitlines()
               if re.fullmatch(r"[0-9a-f]{64} [ *]" + re.escape(path.name), line)]
    with path.open("rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    if matches != [digest]:
        raise ValueError(f"{path.name}: missing, duplicate or wrong checksum ({digest})")
    print(f"{path.name}: {path.stat().st_size} bytes, {digest}")
    return {"file": path.name, "size": path.stat().st_size, "sha256": digest}


def install_snapshot(module, live_blocks=None):
    """Validate the same bounded, sector-padded stream as libinstall."""
    esp = 8 << 20
    header = module[:512]
    data = module[512:]
    if len(header) != 512 or header[:8] != b"LORINST3" or any(header[84:]):
        raise ValueError("missing installation template")
    blocks, = struct.unpack_from("<I", header, 8)
    expected_live, = struct.unpack_from("<I", header, 48)
    if live_blocks is not None and expected_live != live_blocks:
        raise ValueError("live and installation root sizes differ")
    size = esp + blocks * 4096
    if not 0 < blocks <= expected_live <= 32768 or not data or len(data) % 512 or len(data) > size:
        raise ValueError("invalid installation template size")
    stream = zlib.decompressobj()
    try:
        expanded = stream.decompress(data, size + 1)
    except zlib.error as exc:
        raise ValueError("invalid compressed installation template") from exc
    if (len(expanded) != size or not stream.eof or
            len(stream.unused_data) >= 512 or any(stream.unused_data)):
        raise ValueError("invalid installation stream length or padding")
    digest = hashlib.sha256(header[:52])
    digest.update(expanded)
    if digest.digest() != header[52:84]:
        raise ValueError("installation template checksum mismatch")
    if struct.unpack_from("<I", expanded, esp + 1028)[0] != blocks:
        raise ValueError("factory filesystem size differs from descriptor")
    return expanded[:esp], expanded[esp:]


def trust_anchor():
    header = (TOOLS / "herald-keys/trusted_key.h").read_text()
    point = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", header))
    if len(point) != 65 or point[0] != 4:
        raise ValueError("expected the committed uncompressed Herald P-256 point")
    return point


def check_root(image, desktop, version, kernel, elf, pins):
    issues = []
    release = fields(file_bytes(image, "etc/lorica-release") or b"")
    if (file_bytes(image, "etc/lorica-version") != (version + "\n").encode()
            or release.get("NAME") != "LoricaOS" or release.get("VERSION") != version):
        issues.append(f"expected LoricaOS {version}, found {release!r}")
    for path in ("etc/motd", "etc/banner"):
        template = (TOOLS.parent / "rootfs" / path).read_bytes()
        if file_bytes(image, path) != template.replace(b"__LORICA_VERSION__", version.encode()):
            issues.append(f"login banner differs from the OS template: {path}")
    marker = file_bytes(image, "etc/aegis/update/kernel-version")
    if release.get("KERNEL_VERSION") != kernel or marker != (kernel + "\n").encode():
        issues.append(f"kernel: expected {kernel}, lorica-release={release.get('KERNEL_VERSION')}, "
                      f"update marker={marker!r}")
    if file_bytes(image, "etc/aegis/update/aegis.elf") != elf:
        issues.append("update ELF differs from live boot")
    sources = (TOOLS.parent / "rootfs/etc/herald/sources.list").read_bytes()
    if file_bytes(image, "etc/herald/sources.list") != sources:
        issues.append("Herald sources differ from the OS tree")
    # A build sanity check, not proof of signature enforcement. Exercise
    # the actual guest client separately before approving the catalog.
    if trust_anchor() not in (file_bytes(image, "bin/herald") or b""):
        issues.append("OS public point missing from the Herald binary")

    db = {}
    for line in (file_bytes(image, "etc/aegis/herald/db") or b"").decode().splitlines():
        name, ver, _, digest = line.split("\t")
        if name in db:
            raise ValueError(f"duplicate package record: {name}")
        db[name] = ver, digest
    if db.get("loricaos-release") != (version, "built-in"):
        issues.append("wrong built-in system release")
    if not desktop:
        if set(db) != {"loricaos-release"} or file_bytes(image, "bin/lumen") is not None:
            issues.append("unexpected desktop or extra packages on server")
        return issues, db

    # The ownership list alone cannot detect aliases added after unpacking.
    listing = subprocess.check_output(["debugfs", "-R", "ls -p /usr/share/fonts", image],
                                      stderr=subprocess.PIPE, text=True)
    names = [line.split("/")[5] for line in listing.splitlines() if line.startswith("/")]
    if sorted(names) != sorted((".", "..", *FONTS)):
        issues.append("unexpected desktop font directory contents")
    # Image-managed programs aren't in the package loop below. In particular,
    # Setup is live-only and is deliberately removed from the factory image.
    for app in ("gui-installer", "disk-utility", "ipconfig"):
        data = file_bytes(image, f"apps/{app}/{app}")
        if data is not None:
            check_font_paths(app, data)

    if set(db) != set(pins) | {"desktop", "loricaos-release"}:
        issues.append("expected exactly the default desktop, its meta-package and OS record")
    if db.get("desktop", (None,))[0] != version or file_bytes(
            image, "etc/aegis/herald/owners/desktop.list") != b"":
        issues.append(f"missing or invalid desktop {version} meta-package")
    changed = []
    owned = set()
    for name, (ver, pin) in pins.items():
        listing = file_bytes(image, f"etc/aegis/herald/owners/{name}.list")
        files = {}
        for path in (listing or b"").decode().splitlines():
            if (not re.fullmatch(r"[a-zA-Z0-9_.+/-]+", path)
                    or any(p in ("", ".", "..") for p in path.split("/")) or path in owned):
                raise ValueError(f"invalid or duplicate owned path: {path!r}")
            owned.add(path)
            content = file_bytes(image, path)
            if content is None:
                raise ValueError(f"missing {name} payload: {path}")
            files[path] = (None, content)
        if db.get(name, (None,))[0] != ver or not files or fingerprint(files) != pin:
            changed.append(name)
    if changed:
        issues.append(f"{len(changed)}/{len(pins)} version or payload mismatches: " + ", ".join(changed))
    return issues, db


def check_iso(iso, desktop, version, kernel, pins):
    issues = []
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        subprocess.run(["xorriso", "-osirrox", "on", "-indev", iso.resolve(),
                        "-extract", "/boot/rootfs.img", "live",
                        "-extract", "/boot/esp.img", "module",
                        "-extract", "/boot/limine/uefi-boot.img", "optical",
                        "-extract", "/EFI/BOOT/BOOTX64.EFI", "BOOTX64.EFI",
                        "-extract", "/EFI/BOOT/BOOTIA32.EFI", "BOOTIA32.EFI",
                        "-extract", "/boot/aegis.elf", "kernel"], cwd=work,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, check=True)
        # The ISO tree and the El Torito FAT image must carry the same
        # prepared loaders, including any signatures and config enrollment.
        for loader in ("BOOTX64.EFI", "BOOTIA32.EFI"):
            data = subprocess.check_output(["mtype", "-i", work / "optical", "::EFI/BOOT/" + loader])
            if not data or data != (work / loader).read_bytes():
                issues.append(f"optical {loader} differs from ISO loader")
        elf = (work / "kernel").read_bytes()
        lock = (TOOLS / "kernel.sha256").read_text().splitlines()
        hashes = [row.split()[2:] for row in lock if row.split()[:2] == [kernel, "aegis.elf"]]
        if hashes != [[sha(elf)]]:
            issues.append(f"kernel {sha(elf)} does not match the unique aegis.elf {kernel} pin")
        with (work / "live").open("rb") as live:
            live.seek(1028)
            live_blocks = int.from_bytes(live.read(4), "little")
        esp, template = install_snapshot((work / "module").read_bytes(), live_blocks)
        if struct.unpack_from("<H", template, 1024 + 206)[0] != 127:
            issues.append("factory image lacks the 2 TiB ext2 descriptor reserve")
        (work / "esp").write_bytes(esp)
        (work / "template").write_bytes(template)
        for slot in ("aegis.elf", "aegis.old"):
            data = subprocess.check_output(["mtype", "-i", work / "esp", "::boot/" + slot])
            if len(elf) > 3 << 20 or data != elf.ljust(3 << 20, b"\0"):
                issues.append(f"ESP {slot} differs from boot kernel")
        live, db = check_root(work / "live", desktop, version, kernel, elf, pins)
        installed, records = check_root(work / "template", desktop, version, kernel, elf, pins)
        for msg in dict.fromkeys(live + installed):
            where = "live + template" if msg in live and msg in installed else (
                "live" if msg in live else "template")
            issues.append(f"{where}: {msg}")
        if db != records:
            issues.append("live and installation package records differ")
        return issues, db, elf


def verified_index(repo):
    # Use the OS trust anchor, never key.pub supplied by the same catalog.
    point = trust_anchor()
    sources = (TOOLS.parent / "rootfs/etc/herald/sources.list").read_text().splitlines()
    source, = [line.split() for line in sources if line.strip() and not line.lstrip().startswith("#")]
    _, suite, component = source
    root = repo / "dists" / suite
    release = (root / "Release").read_bytes()
    with tempfile.TemporaryDirectory() as tmp:
        key = Path(tmp) / "key.der"
        # SubjectPublicKeyInfo prefix: id-ecPublicKey, prime256v1, 65-byte point.
        key.write_bytes(bytes.fromhex("3059301306072a8648ce3d020106082a8648ce3d030107034200") + point)
        result = subprocess.run(["openssl", "dgst", "-sha256", "-keyform", "DER", "-verify", key,
                                 "-signature", root / "Release.sig"], input=release, capture_output=True)
        if result.returncode:
            raise ValueError("Release signature failed with the OS trust anchor")
    path = f"{component}/binary-x86_64/Packages"
    index = (root / path).read_bytes()
    rows = release.decode().splitlines()
    for field, value in (("Suite", suite), ("Architectures", "x86_64"), ("Components", component)):
        matches = [line.split()[1:] for line in rows if line.startswith(field + ": ")]
        if len(matches) != 1 or value not in matches[0]:
            raise ValueError(f"wrong Release {field}: expected {value}")
    if rows.count("SHA256:") != 1:
        raise ValueError("expected one Release SHA256 section")
    entries = []
    for line in rows[rows.index("SHA256:") + 1:]:
        if not line.startswith((" ", "\t")):
            break
        if line.split()[-1:] == [path]:
            entries.append(line.split())
    if entries != [[sha(index), str(len(index)), path]]:
        raise ValueError(f"unverified index: {path}")
    return index.decode()


def check_catalog(repo, index, db, version, kernel, elf):
    packages = {}
    for paragraph in index.strip().split("\n\n"):
        row = {}
        for line in paragraph.splitlines():
            key, sep, value = line.partition(":")
            if not sep or key in row:
                raise ValueError(f"invalid or duplicate catalog field: {key}")
            row[key] = value.strip()
        name = row["Package"]
        if name in packages or row["Architecture"] != "x86_64":
            raise ValueError(f"duplicate or wrong-arch package: {name}")
        packages[name] = row
    pins = inventory()
    archives = {}
    for name in [*pins, "desktop", "loricaos-release"]:
        row = packages[name]
        ver = pins[name][0] if name in pins else version
        path = f"pool/{name[0]}/{name}/{name}_{ver}_x86_64.hpkg"
        if row["Version"] != ver or row["Filename"] != path:
            raise ValueError(f"wrong catalog version or path: {name}")
        data = (repo / path).read_bytes()
        if sha(data) != row["SHA256"] or str(len(data)) != row["Size"]:
            raise ValueError(f"pool mismatch: {name}")
        archives[name] = {"version": ver, "sha256": sha(data), "size": len(data)}
        manifest, files = read_package(data)
        meta = fields(manifest)
        if name == "loricaos-release":
            expected = {
                "etc/lorica-version": version + "\n",
                "etc/lorica-release": f"NAME=LoricaOS\nVERSION={version}\nKERNEL_VERSION={kernel}\n",
                "etc/aegis/update/kernel-version": kernel + "\n",
                "etc/aegis/update/pending": f"version={version}\nkernel={kernel}\n",
            }
            if (not release_manifest(meta, version)
                    or files["etc/aegis/update/aegis.elf"][1] != elf
                    or any(files[p][1] != text.encode() for p, text in expected.items())):
                raise ValueError("update package and ISO disagree")
        else:
            validate(name, ver, "x86_64", meta, files)
            if (db[name] != (ver, sha(data)) or row.get("Depends", "") != meta.get("depends", "")
                    or (name in pins and fingerprint(files) != pins[name][1])):
                raise ValueError(f"catalog, desktop DB or lock mismatch: {name}")
    return archives


def rehearsal_inputs(directory):
    pins, archives = {}, {}
    for name, path, version, _ in rehearsal(directory):
        data = path.read_bytes()
        manifest, files = read_package(data)
        validate(name, version, "x86_64", fields(manifest), files)
        archives[name] = {"version": version, "sha256": sha(data), "size": len(data)}
        if name != "desktop":
            pins[name] = version, fingerprint(files)
    return pins, archives


def check_sdk(path):
    version, header = sdk_identity()
    prefix = f"glyph-{version}/"
    with tarfile.open(path, "r:gz") as tar:
        wire = tar.extractfile(prefix + "include/lumen_proto.h").read()
        if (tar.extractfile(prefix + "VERSION").read().decode().strip() != version
                or sha(wire) != header):
            raise ValueError("SDK version or protocol differs from Setup")
        check_font_paths("Glyph SDK", tar.extractfile(prefix + "lib/libglyph.a").read())
    protocol, = re.findall(rb"^#define\s+LUMEN_VERSION\s+(\d+)u?\s*$", wire, re.M)
    return {"version": version, "sha256": sha(path.read_bytes()),
            "lumen_protocol": int(protocol), "lumen_proto_sha256": header}


def base_inputs():
    """Record the source lock separately from checksums measured on the ISOs."""
    version = (TOOLS.parent / "COREUTILS_VERSION").read_text().strip()
    core, filename = (TOOLS / "coreutils.sha256").read_text().split()
    if filename != f"coreutils-{version}.hpkg":
        raise ValueError("coreutils version and checksum file disagree")
    limine, bundle = (TOOLS / "limine/VERSION").read_text().splitlines()[0].split()
    if not all(re.fullmatch("[a-f0-9]{64}", digest) for digest in (core, bundle)):
        raise ValueError("invalid coreutils or Limine checksum")
    return {"coreutils": {"version": version, "sha256": core},
            "limine": {"version": limine, "sha256": bundle}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("desktop", "server", "sums"):
        parser.add_argument("--" + arg, required=True, type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--catalog", type=Path, help="verify distribution lock and signed catalog")
    mode.add_argument("--rehearsal-packages", type=Path, help="unsigned rehearsal only, NOT release approval")
    parser.add_argument("--manifest", type=Path, help="write new JSON report only on success (requires --sdk)")
    parser.add_argument("--sdk", type=Path, help="exact Glyph SDK archive used for this cohort")
    args = parser.parse_args()
    if args.manifest and not args.sdk:
        parser.error("--manifest requires --sdk")
    version = (TOOLS.parent / "VERSION").read_text().strip()
    kernel = (TOOLS.parent / "KERNEL_VERSION").read_text().strip()
    sums = args.sums.read_text()
    sdk = check_sdk(args.sdk) if args.sdk else None
    pins = inventory()
    if args.rehearsal_packages:
        pins, archives = rehearsal_inputs(args.rehearsal_packages)
    media = {}
    errors = []
    for iso, desktop in ((args.desktop, True), (args.server, False)):
        profile = "desktop" if desktop else "server"
        media[profile] = checksum(iso, sums)
        expected = f"loricaos-{profile}-{version}.iso"
        if iso.name != expected:
            errors.append(f"{iso.name}: expected distribution filename {expected}")
        issues, db, elf = check_iso(iso, desktop, version, kernel, pins)
        errors.extend(f"{iso.name}: {issue}" for issue in issues)
        if desktop and args.rehearsal_packages:
            for name, archive in archives.items():
                if db.get(name) != (archive["version"], archive["sha256"]):
                    errors.append(f"rehearsal archive differs from desktop DB: {name}")
        elif desktop:
            try:
                archives = check_catalog(args.catalog, verified_index(args.catalog), db, version, kernel, elf)
            except (KeyError, OSError, ValueError) as exc:
                errors.append(f"catalog: {exc}")
    if errors:
        sys.exit("\n".join(errors))
    if args.manifest:
        for name, (_, digest) in pins.items():
            archives[name]["payload_sha256"] = digest
        report = {"mode": "unsigned-rehearsal" if args.rehearsal_packages else "signed-catalog",
                  "arch": "x86_64", "loricaos": version, "glyph": sdk, "media": media,
                  "aegis": {"version": kernel, "sha256": sha(elf)}, "packages": archives,
                  "build_pins": base_inputs()}
        with args.manifest.open("x") as out:
            json.dump(report, out, indent=2, sort_keys=True)
            out.write("\n")
    if args.rehearsal_packages:
        print(f"LoricaOS {version}: rehearsal media and archives agree; release pins and catalog NOT checked")
    else:
        print(f"LoricaOS {version}: x86-64 media, release pins and staged default catalog agree")


if __name__ == "__main__":
    try:
        main()
    except (KeyError, OSError, ValueError, RuntimeError, tarfile.TarError, subprocess.CalledProcessError) as error:
        sys.exit(f"check-release: {error}")
