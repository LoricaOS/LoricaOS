#!/usr/bin/env python3
"""One desktop inventory and payload check for ISO and catalog builds."""
import argparse
import hashlib
import io
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile


TOOLS = Path(__file__).resolve().parent
LOCK = TOOLS / "components.list"
MACHINES = {"x86_64": 62, "arm64": 183}
SERVICES = {"bastion", "citadel-dock", "lumen-shell", "lumen-probe"}
FONT_DIR = "usr/share/fonts/"
FONTS = ("LoricaSans-Regular.ttf", "LoricaMono-Regular.ttf")
FONT_PATHS = {FONT_DIR + filename for filename in FONTS}
BINARIES = {"lumen": "lumen", "bastion": "bastion", "citadel-dock": "citadel-dock",
            "lumen-shell": "lumen-shell", "lumen-applications-menu": "applications",
            "lumen-dbg": "lumen-probe"}


def inventory(extras=False, *, lock=None):
    """Preserve lock order: the desktop meta-package uses this exact list."""
    entries = {}
    lock = LOCK if lock is None else lock
    paths = [lock]
    if extras:
        paths.append(TOOLS / "catalog-extras.list")
    for path in paths:
        for number, line in enumerate(path.read_text().splitlines(), 1):
            fields = line.partition("#")[0].split()
            if not fields:
                continue
            name = fields[0]
            if (not re.fullmatch(r"[a-z0-9][a-z0-9-]{0,62}", name)
                    or name in entries or name in {"desktop", "loricaos-release", "gui-installer"}
                    or len(fields) != (3 if path == lock else 1)):
                raise ValueError(f"{path}:{number}: malformed or duplicate component {name}")
            if path == lock:
                _, version, pin = fields
                if not re.fullmatch(r"\d+(\.\d+)*", version) or not re.fullmatch("[a-f0-9]{64}", pin):
                    raise ValueError(f"{path}:{number}: invalid version or payload fingerprint")
                entries[name] = (version, pin)
            else:
                entries[name] = (None, None)
        # Both the manifest and Packages reader have char depends[256].
        if path == lock and (not entries or len(" ".join(entries)) >= 256):
            raise ValueError(f"{path}: empty desktop or dependencies exceed Herald's 255 bytes")
    return entries


def read_package(data):
    """Only regular files have owners. Do not let a later entry replace one."""
    files = {}
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:") as archive:
        for member in archive:
            path = member.name.removeprefix("./")
            if any(part in ("", ".", "..") for part in path.split("/")) or not re.fullmatch(
                    r"[a-zA-Z0-9_.+/-]+", path):
                raise ValueError(f"invalid package path: {path!r}")
            if member.isdir():
                continue
            if not member.isfile() or path in files:
                raise ValueError(f"duplicate or unsupported package member: {path}")
            files[path] = (member.mode, archive.extractfile(member).read())
    if next(iter(files), None) != "manifest":
        raise ValueError("expected manifest first")
    return files.pop("manifest")[1], files


def elf_for(data, arch):
    return (len(data) >= 64 and data[:6] == b"\x7fELF\x02\x01"
            and int.from_bytes(data[18:20], "little") == MACHINES[arch])


def fingerprint(files):
    # Same bytes as the original LC_ALL=C sorted `sha256sum ./path` lines.
    # Manifest and timestamps are deliberately excluded from payload pins.
    digest = hashlib.sha256()
    for path, (_, data) in sorted(files.items()):
        digest.update(f"{hashlib.sha256(data).hexdigest()}  ./{path}\n".encode())
    return digest.hexdigest()


def fields(data):
    result = {}
    for line in data.decode().splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        key, sep, value = line.partition("=")
        if not sep or key in result:
            raise ValueError(f"invalid or duplicate field: {key}")
        result[key] = value
    return result


def sdk_identity():
    os_root = TOOLS.parent
    return ((os_root / "GLYPH_VERSION").read_text().strip(),
            hashlib.sha256((os_root / "user/lib/glyph/lumen_proto.h").read_bytes()).hexdigest())


def check_font_paths(name, data):
    """Check literal paths in statically linked Glyph consumers, including the SDK."""
    paths = set(re.findall(rb"/usr/share/fonts/[^\0]*", data))
    expected = {b"/" + path.encode() for path in FONT_PATHS}
    if paths != expected:
        raise ValueError(f"{name}: compiled font paths differ from the desktop; rebuild with matching Glyph")


def validate(name, version, arch, manifest, files):
    if (manifest.get("id") != name or manifest.get("class") != "system"
            or not manifest.get("name") or manifest.get("arch") != arch
            or manifest.get("version") != version or not re.fullmatch(r"\d+(\.\d+)*", version)
            or len(version) >= 32 or manifest.get("exec")):
        raise ValueError(f"invalid {arch} manifest for {name} {version}")
    if name == "desktop":
        if files or manifest.get("depends") != " ".join(inventory()):
            raise ValueError("desktop must depend on exactly the default set and own no payload")
        return
    if (manifest.get("glyph"), manifest.get("lumen_proto_sha256")) != sdk_identity():
        raise ValueError(f"{name}: Glyph version or protocol differs from Setup")
    if manifest.get("depends", "") != ("" if name == "lumen" else "lumen"):
        raise ValueError(f"wrong dependencies for {name}")

    binary = BINARIES.get(name, name.removeprefix("lumen-"))
    exe = f"bin/{binary}" if name in BINARIES else f"apps/{binary}/{binary}"

    def required(path):
        if path not in files or not files[path][1]:
            raise ValueError(f"{name}: missing or empty {path}")
        return files[path][1]

    elf = required(exe)
    if not files[exe][0] & 0o111 or not elf_for(elf, arch):
        raise ValueError(f"{exe}: expected executable {arch} ELF")
    if name != "lumen-dbg":
        required(f"etc/aegis/caps.d/{binary}")
    if name not in BINARIES:
        ini = fields(required(f"apps/{binary}/app.ini"))
        if not ini.get("name") or ini.get("exec", binary) != binary:
            raise ValueError(f"{name}: app.ini does not launch {exe}")
    if binary in SERVICES:
        base = f"etc/vigil/services/{binary}/"
        required(base + "user")
        required(base + "policy")
        if required(base + "run").strip() != f"/{exe}".encode() or required(base + "mode").strip() != b"graphical":
            raise ValueError(f"{name}: wrong Vigil command or mode")
    # Glyph is statically linked. A matching protocol alone doesn't mean a
    # cached client opens the fonts that this desktop actually ships.
    if name != "lumen-dbg":  # Headless protocol probe, no renderer.
        check_font_paths(name, elf)
    for path in files:
        if path.startswith(FONT_DIR) and (name != "lumen" or path not in FONT_PATHS):
            raise ValueError(f"{name}: unexpected desktop font {path}")
    if name == "lumen":
        for asset in ("logo.raw", "wallpaper.png", "dawn.png", "ridge.png"):
            required("usr/share/" + asset)
        for font in FONTS:
            if required(FONT_DIR + font) != (TOOLS.parent / "assets" / font).read_bytes():
                raise ValueError(f"lumen: desktop font differs from OS asset: {font}")
    return exe


def collect(packages, arch, overlay=None):
    """Validate exact inputs before exposing a merged tree or package DB."""
    owners = {}
    db = []
    for name, path, version, pin in packages:
        data = path.read_bytes()
        manifest, files = read_package(data)
        fp = fingerprint(files)
        if pin and pin != fp:
            raise ValueError(f"FINGERPRINT MISMATCH for {name} in {path}: locked {pin}, found {fp}")
        meta = fields(manifest)
        # Only explicitly selected candidates take their version from the archive.
        if version is None:
            version = meta.get("version", "")
        exe = validate(name, version, arch, meta, files)
        for dest, (mode, content) in files.items():
            if dest in owners:
                raise ValueError(f"duplicate owner of {dest}: {owners[dest][0]} and {name}")
            if (dest.startswith(("etc/aegis/herald/", "apps/gui-installer/", "apps/disk-utility/",
                                 "apps/ipconfig/", "etc/aegis/network-"))
                    or dest in {"etc/aegis/caps.d/gui-installer", "etc/aegis/caps.d/disk-utility",
                                "etc/aegis/caps.d/ipconfig", "etc/aegis/caps.d/netprofile",
                                "bin/netprofile"}):
                raise ValueError(f"{name} cannot own image-managed path {dest}")
            if dest != exe and (mode & 0o111 or content.startswith(b"\x7fELF")):
                raise ValueError(f"{name}: unexpected executable {dest}")
            # Compare non-binary content across architectures. Executables
            # must match by owner and path, not by machine code.
            owners[dest] = (name, None if dest == exe else hashlib.sha256(content).digest())
            if overlay:
                target = overlay / dest
                target.parent.mkdir(exist_ok=True, parents=True)
                target.write_bytes(content)
                target.chmod(0o755 if dest == exe else 0o644)
        if overlay:
            owner = overlay / f"etc/aegis/herald/owners/{name}.list"
            owner.parent.mkdir(exist_ok=True, parents=True)
            owner.write_text("".join(f"{p}\n" for p in files))
        db.append(f"{name}\t{version}\t\t{hashlib.sha256(data).hexdigest()}\n")
        print(f"{name} {version} {arch} {fp}" + (" OK (pinned)" if pin else ""))
    print(f"Verified {len(db)} packages, {len(owners)} owned files")
    return "".join(db), owners


def downloads(candidate):
    locked = inventory()
    if candidate:
        local = {p.stem for p in candidate.glob("*.hpkg") if p.is_file()}
        if not local:
            raise ValueError(f"No candidate packages in {candidate}")
        if local - locked.keys():
            raise ValueError(f"Not a desktop component: {sorted(local - locked.keys())}")
    cache = Path("vendor/components")
    cache.mkdir(parents=True, exist_ok=True)
    for name, (version, pin) in locked.items():
        if candidate and name in local:
            print(f"[candidate] {name} LOCAL CANDIDATE")
            yield name, candidate / f"{name}.hpkg", None, None
            continue
        path = cache / f"{name}-{version}.hpkg"
        if not path.exists():
            url = f"https://github.com/LoricaOS/{name}/releases/download/v{version}/{name}.hpkg"
            with tempfile.NamedTemporaryFile(dir=cache, delete=False) as tmp:
                try:
                    subprocess.run(["curl", "-fsSL", url], stdout=tmp, check=True)
                    Path(tmp.name).replace(path)
                finally:
                    Path(tmp.name).unlink(missing_ok=True)
        yield name, path, version, pin


def built(directory, arch, sources, extras):
    suffix = "" if arch == "x86_64" else "-arm64"
    for name in inventory(extras):
        version = (sources / name / "VERSION").read_text().strip()
        yield name, directory / f"{name}{suffix}.hpkg", version, None
    version = (TOOLS.parent / "VERSION").read_text().strip()
    yield "desktop", directory / f"desktop_{version}_{arch}.hpkg", version, None


def preview(directory):
    """Apply the alpha's independent payload lock to the entire image cohort."""
    version = (TOOLS.parent / "VERSION").read_text().strip()
    pins = inventory(lock=TOOLS / "ci/components.list")
    if list(pins) != list(inventory()) or not (TOOLS.parent / "PRERELEASE").is_file():
        raise ValueError("preview requires a prerelease and the entire ordered desktop inventory")
    for name, (declared, pin) in pins.items():
        if declared != version:
            raise ValueError(f"{name}: expected preview version {version}, got {declared}")
        yield name, directory / f"{name}.hpkg", declared, pin
    yield "desktop", directory / f"desktop_{version}_x86_64.hpkg", version, None


def rehearsal(directory):
    """Require a complete source build. No release-cache fallback or substitutions."""
    version = (TOOLS.parent / "VERSION").read_text().strip()
    for name in inventory():
        yield name, directory / f"{name}.hpkg", version, None
    yield "desktop", directory / f"desktop_{version}_x86_64.hpkg", version, None


def release_manifest(meta, version):
    """The shared system release must apply to both unconverted profiles."""
    expected = {"id": "loricaos-release", "class": "system", "arch": "x86_64", "version": version,
                "update-schema": "1", "update-profile": "both"}
    return (all(meta.get(k) == v for k, v in expected.items()) and len(version) < 32
            and bool(re.fullmatch(r"[0-9]{1,19}(\.[0-9]{1,19})*", version)))


def check_release(directory):
    version = (TOOLS.parent / "VERSION").read_text().strip()
    path = directory / f"loricaos-release_{version}_x86_64.hpkg"
    manifest, files = read_package(path.read_bytes())
    meta = fields(manifest)
    if not release_manifest(meta, version):
        raise ValueError(f"wrong system release manifest: {path}")
    elf = files["etc/aegis/update/aegis.elf"][1]
    kernel = (TOOLS.parent / "KERNEL_VERSION").read_text().strip()
    if files["etc/aegis/update/kernel-version"][1].startswith(b"local-"):
        kernel = "local-" + hashlib.sha256(elf).hexdigest()[:16]
    marker = f"version={version}\nkernel={kernel}\n".encode()
    if (files["etc/aegis/update/pending"][1] != marker
            or files["etc/aegis/update/kernel-version"][1] != (kernel + "\n").encode()
            or files["etc/lorica-release"][1] !=
            f"NAME=LoricaOS\nVERSION={version}\nKERNEL_VERSION={kernel}\n".encode()
            or not elf_for(elf, "x86_64")):
        raise ValueError(f"wrong system release payload: {path}")


def check_slots(directory, repo):
    # Chancery's add replaces a pool slot. Check *all* before the first add.
    for path in directory.glob("*.hpkg"):
        data = path.read_bytes()
        meta = fields(read_package(data)[0])
        name = meta["id"]
        slot = repo / "pool" / name[0] / name / f"{name}_{meta['version']}_{meta['arch']}.hpkg"
        if slot.exists() and slot.read_bytes() != data:
            raise ValueError(f"refusing to replace {slot}; use a new version")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    commands = cli.add_subparsers(dest="command", required=True)
    commands.add_parser("list").add_argument("--extras", action="store_true")
    commands.add_parser("fingerprint").add_argument("hpkg", type=Path)
    commands.add_parser("fetch").add_argument("--candidate", type=Path)
    for name in ("rehearse", "creator", "preview"):
        commands.add_parser(name).add_argument("packages", type=Path)
    check = commands.add_parser("check")
    check.add_argument("arch", choices=MACHINES)
    check.add_argument("packages", type=Path)
    check.add_argument("--sources", type=Path, required=True)
    check.add_argument("--extras", action="store_true")
    check.add_argument("--overlay", action="store_true", help="stage the ARM64 image")
    parity = commands.add_parser("parity")
    parity.add_argument("x86_64", type=Path)
    parity.add_argument("arm64", type=Path)
    parity.add_argument("--sources", type=Path, required=True)
    commands.add_parser("release").add_argument("directory", type=Path)
    slots = commands.add_parser("slots")
    slots.add_argument("directory", type=Path)
    slots.add_argument("repo", type=Path)
    args = cli.parse_args()
    if args.command == "list":
        print(*inventory(args.extras), sep="\n")
        return
    if args.command == "fingerprint":
        print(fingerprint(read_package(args.hpkg.read_bytes())[1]))
        return
    if args.command == "release":
        check_release(args.directory)
        return
    if args.command == "slots":
        check_slots(args.directory, args.repo)
        return
    if args.command == "parity":
        check_release(args.x86_64)
        _, x86 = collect(built(args.x86_64, "x86_64", args.sources, True), "x86_64")
        _, arm = collect(built(args.arm64, "arm64", args.sources, True), "arm64")
        for path in sorted(x86.keys() | arm.keys()):
            if x86.get(path) != arm.get(path):
                raise ValueError(f"catalog owner or data mismatch: {path}")
        print(f"Catalog parity: {len(arm)} paths, matching owners and non-executable contents")
        return
    if args.command in ("rehearse", "creator", "preview"):
        parent = {"creator": "creator", "rehearse": "desktop-rehearsal",
                  "preview": "desktop-preview"}[args.command]
        overlay = Path("build") / parent / "desktop-overlay"
        packages = preview(args.packages) if args.command == "preview" else rehearsal(args.packages)
        arch = "x86_64"
    elif args.command == "fetch":
        parent = Path("build/desktop-candidate" if args.candidate else "build")
        overlay = parent / "desktop-overlay"
        if args.candidate and args.candidate.resolve().is_relative_to(parent.resolve()):
            raise ValueError("Stage candidate inputs outside build/desktop-candidate/")
        packages, arch = downloads(args.candidate), "x86_64"
    else:
        arch = args.arch
        packages = built(args.packages, arch, args.sources, args.extras)
        if not args.overlay:
            collect(packages, arch)
            return
        if args.extras or arch != "arm64":
            cli.error("--overlay requires the ARM64 desktop set, without extras")
        overlay = Path("build/arm64-desktop/desktop-overlay")
    overlay.parent.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=overlay.parent) as tmp:
        tree = Path(tmp) / "payload"
        db, _ = collect(packages, arch, tree)
        if overlay.exists():
            shutil.rmtree(overlay)
        tree.rename(overlay)
        Path(str(overlay) + ".db").write_text(db)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, tarfile.TarError, subprocess.CalledProcessError) as exc:
        sys.exit(f"desktop-packages: {exc}")
