#!/usr/bin/env python3
"""Replay the unmerged v2 app handoffs without modifying a checkout or the release lock."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import tempfile

from desktop_packages import TOOLS, inventory


# Single-app diffs apply inside the repository, multi-app ones at its parent.
# Keep chronological order: the later passes modify the earlier results.
PATCHES = [
    "lumen-calculator-pass05", "lumen-run-pass06", "lumen-filemanager-pass07",
    "lumen-editor-pass07", "lumen-terminal-pass07", "v2-glass-clients",
    "lumen-settings-pass08", "v2-settings-clients", "v2-network-clients",
    "lumen-settings-pass085", "lumen-sysmon-pass085", "v2-catalog-clients",
    "lumen-minesweeper-pass10", "lumen-settings-pass13", "lumen-video-pass13",
    "v2-volume-clients", "lumen-netman-pass142", "lumen-settings-pass142",
    "lumen-netman-pass142i", "lumen-settings-pass142i",
    "lumen-netman-pass142j", "lumen-settings-pass142j",
    "v2-session-clients", "lumen-settings-pass143", "lumen-settings-pass144",
    "v2-font-clients", "lumen-filemanager-pass145", "lumen-editor-pass145",
    "lumen-settings-pass149", "v2-afterglow-menus", "lumen-settings-pass149keys",
    "lumen-editor-pass145tabs", "lumen-filemanager-pass145views",
    "lumen-filemanager-pass145ops", "v2-stride-everyday", "v2-stride-catalog",
]

# The standalone builds used to accept any leftover toolkit/include/glyph.h.
SDK_RULE = r"""# Check for a stale v1 SDK even when glyph.h still exists.
.PHONY: check-toolkit
toolkit/.ready: check-toolkit
	@set -eu; \
	if [ "$$(cat toolkit/VERSION 2>/dev/null)" != "$(GLYPH_VERSION)" ] || \
	   [ ! -s toolkit/include/lumen_proto.h ] || [ ! -s toolkit/lib/libglyph.a ]; then \
	    sh tools/fetch-glyph.sh "$(GLYPH_VERSION)" toolkit; \
	    test "$$(cat toolkit/VERSION)" = "$(GLYPH_VERSION)"; \
	    touch $@; \
	elif [ ! -f $@ ]; then touch $@; fi
"""


def pins():
    result = {}
    for line in (TOOLS / "v2-apps.list").read_text().splitlines():
        if not line.partition("#")[0].strip():
            continue
        name, revision, digest = line.split()
        if (name in result or not re.fullmatch("[a-f0-9]{40}", revision)
                or not re.fullmatch("[a-f0-9]{64}", digest)):
            raise ValueError(f"invalid or duplicate source pin: {name}")
        result[name] = revision, digest
    attached = {"lumen", "bastion", "citadel-dock", "lumen-shell",
                "lumen-applications-menu", "lumen-dbg"}
    if set(result) != inventory(True).keys() - attached:
        raise ValueError("app handoff list does not cover the expected desktop and extras")
    return result


def prepare(app):
    make = app / "Makefile"
    text = make.read_text()
    rule = "toolkit/include/glyph.h:\n\tsh tools/fetch-glyph.sh $(GLYPH_VERSION) toolkit\n"
    if text.count(rule) != 1:
        raise ValueError(f"{make}: unexpected toolkit rule")
    text = text.replace(rule, SDK_RULE)
    text, count = re.subn(r"^((?:component|video)\.elf: \$\(SRCS\)).*? toolkit/include/glyph\.h",
                          r"\1 VERSION toolkit/.ready $(wildcard src/*.h toolkit/include/*.h toolkit/lib/*.a)",
                          text, flags=re.M)
    if count != 1:
        raise ValueError(f"{make}: unexpected compile rule")
    make.write_text(text)
    pack = app / "tools/pack.sh"
    text = pack.read_text()
    marker = ' > "$STAGE/manifest"\n'
    if text.count(marker) != 1:
        raise ValueError(f"{pack}: unexpected manifest rule")
    pack.write_text(text.replace(marker, marker + r'''sdk=$(cat toolkit/VERSION)
wire=$(sha256sum toolkit/include/lumen_proto.h)
printf 'glyph=%s\nlumen_proto_sha256=%s\n' "$sdk" "${wire%% *}" >> "$STAGE/manifest"
'''))
    (app / "VERSION").write_bytes((TOOLS.parent / "VERSION").read_bytes())
    (app / "GLYPH_VERSION").write_bytes((TOOLS.parent / "GLYPH_VERSION").read_bytes())
    prerelease = TOOLS.parent / "PRERELEASE"
    if prerelease.is_file():
        (app / "PRERELEASE").write_bytes(prerelease.read_bytes())


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("destination", type=Path, help="new directory for the 16 app sources")
    cli.add_argument("--archives", type=Path, help="offline: read <id>-<commit>.tar.gz here")
    args = cli.parse_args()
    dest = args.destination.absolute()
    if dest.exists():
        cli.error("destination must not exist")
    sources = pins()
    with tempfile.TemporaryDirectory(dir=dest.parent) as temp:
        root = Path(temp) / "src"
        root.mkdir()
        for name, (rev, expected) in sources.items():
            base = f"{name}-{rev}"
            archive = (args.archives or Path(temp)) / f"{base}.tar.gz"
            if not args.archives:
                subprocess.run(["curl", "-fsSL", "--retry", "2", "-o", archive,
                                f"https://codeload.github.com/LoricaOS/{name}/tar.gz/{rev}"],
                               check=True)
            if hashlib.sha256(archive.read_bytes()).hexdigest() != expected:
                raise ValueError(f"{archive}: source checksum mismatch")
            with tarfile.open(archive) as tar:
                tar.extractall(root, filter="data")
            (root / base).rename(root / name)

        # Never let git apply discover the surrounding OS checkout.
        env = dict(os.environ, GIT_CEILING_DIRECTORIES=str(root.parent))
        for patch in PATCHES:
            cwd = root if patch.startswith("v2-") else root / patch.split("-pass")[0]
            subprocess.run(["git", "apply", TOOLS.parent / f"docs/{patch}.patch"],
                           cwd=cwd, env=env, check=True)
        for name in sources:
            prepare(root / name)
        subprocess.run([sys.executable, TOOLS / "component-workflows.py", "--write",
                        root, *sources], check=True)
        root.rename(dest)
    print(f"Prepared {len(sources)} unreleased v2 app trees in {dest}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, tarfile.TarError, subprocess.CalledProcessError) as exc:
        sys.exit(f"stage-v2-apps: {exc}")
