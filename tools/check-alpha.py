#!/usr/bin/env python3
"""Fetch the matching source alpha and verify it against this LoricaOS tree."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from desktop_packages import TOOLS, inventory


ROOT = TOOLS.parent


def source_pins(components):
    pins = {}
    for line in (TOOLS / "alpha-sources.list").read_text().splitlines():
        fields = line.partition("#")[0].split()
        if not fields:
            continue
        name, commit = fields
        if name in pins or not re.fullmatch("[0-9a-f]{40}", commit):
            raise ValueError(f"invalid or duplicate alpha pin: {name}")
        pins[name] = commit
    expected = {"Aegis", "glyph", *components}
    if pins.keys() != expected:
        raise ValueError(f"alpha inventory mismatch: {sorted(expected ^ pins.keys())}")
    return pins


def fetch(name, tag, commit, dest):
    # Fetch the exact ref, never a branch (even one with the same name).
    base = ["git", "-C", dest]
    subprocess.run(["git", "init", "-q", dest], check=True)
    ref = f"refs/tags/{tag}"
    subprocess.run([*base, "fetch", "-q", "--depth=1", "--no-tags",
                    f"https://github.com/LoricaOS/{name}.git", f"{ref}:{ref}"], check=True)
    actual = subprocess.check_output([*base, "rev-parse", ref + "^{commit}"], text=True).strip()
    if actual != commit:
        raise ValueError(f"{name} {tag} points at {actual}, expected {commit}")
    subprocess.run([*base, "checkout", "-q", "--detach", commit], check=True)


def compare_app(staged, tagged):
    # Compare file names, content and Git's executable bit, not archive timestamps.
    paths = subprocess.check_output(["git", "-C", tagged, "ls-files", "-z"]).decode()
    tracked = set(paths.rstrip("\0").split("\0"))
    replayed = {str(p.relative_to(staged)) for p in staged.rglob("*") if p.is_file()}
    if tracked != replayed:
        raise ValueError(f"{tagged.name}: different paths: {sorted(tracked ^ replayed)}")
    for path in sorted(tracked):
        a, b = staged / path, tagged / path
        if (a.is_symlink() or b.is_symlink() or (a.stat().st_mode ^ b.stat().st_mode) & 0o100
                or a.read_bytes() != b.read_bytes()):
            raise ValueError(f"{tagged.name}/{path}: tagged source differs from replay")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path, help="new directory for verified sibling sources")
    parser.add_argument("--archives", type=Path, help="local base archives for stage-v2-apps.py")
    args = parser.parse_args()
    version = (ROOT / "VERSION").read_text().strip()
    suffix = (ROOT / "PRERELEASE").read_text().strip()
    if not re.fullmatch(r"\d+\.\d+\.\d+", version) or not re.fullmatch(r"alpha\.[1-9]\d*", suffix):
        parser.error("expected a numeric VERSION and alpha.N PRERELEASE")
    tag = f"v{version}-{suffix}"
    components = inventory(True)
    pins = source_pins(components)
    dest = args.destination.absolute()
    if dest.exists():
        parser.error("destination must not exist")
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        sources = Path(tmp) / "sources"
        sources.mkdir()
        for name, commit in pins.items():
            repo = sources / name
            fetch(name, tag, commit, repo)
            fields = ["VERSION", "PRERELEASE"]
            if name in components:
                fields.append("GLYPH_VERSION")
            for field in fields:
                if (repo / field).read_bytes() != (ROOT / field).read_bytes():
                    raise ValueError(f"{name}: mismatched {field}")
            print(f"{name} {tag} {commit}")
        for name, field in (("Aegis", "KERNEL_VERSION"), ("glyph", "GLYPH_VERSION")):
            if (sources / name / "VERSION").read_bytes() != (ROOT / field).read_bytes():
                raise ValueError(f"{name}: mismatched {field}")
        # Compare the header shipped in the preview SDK, leaving the source
        # archives untouched for the tag and workflow checks below.
        header = Path("glyph/lib/glyph/lumen_proto.h")
        sdk = Path(tmp) / "sdk"
        (sdk / header).parent.mkdir(parents=True)
        (sdk / header).write_bytes((sources / header).read_bytes())
        if (ROOT / "PRERELEASE").is_file() and (ROOT / "GLYPH_VERSION").read_text().strip() == "2.0.0":
            # A destination under build/ lives inside the OS checkout.
            # Apply relative to the staging tree even in that case.
            env = dict(os.environ, GIT_CEILING_DIRECTORIES=str(sdk.parent.resolve()))
            for patch in ("v2-desktop-polish.patch", "v2-workbench.patch"):
                subprocess.run(["git", "apply", f"--include={header}", ROOT / "docs" / patch],
                               cwd=sdk, env=env, check=True)
        if (sdk / header).read_bytes() != (ROOT / "user/lib/glyph/lumen_proto.h").read_bytes():
            raise ValueError("Glyph and Setup protocol headers differ")
        subprocess.run([sys.executable, "-B", TOOLS / "component-workflows.py",
                        sources, "glyph", *components], check=True)
        staged = Path(tmp) / "replay"
        options = ["--archives", args.archives] if args.archives else []
        subprocess.run([sys.executable, "-B", TOOLS / "stage-v2-apps.py", staged, *options], check=True)
        for app in staged.iterdir():
            compare_app(app, sources / app.name)
        sources.rename(dest)
    print(f"Verified {tag}: {len(pins)} sibling repositories in {dest}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        sys.exit(f"check-alpha: {exc}")
