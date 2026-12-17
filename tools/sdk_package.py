#!/usr/bin/env python3
"""Reject wrong-architecture or system packages before building the SDK guest."""
from pathlib import Path
import sys

from desktop_packages import elf_for, fields, read_package


def check(package):
    manifest, files = read_package(package)
    if fields(manifest) != {"id": "milestone", "name": "Milestone", "exec": "milestone",
                            "version": "1.0.0", "depends": "lumen", "arch": "x86_64"}:
        raise ValueError("Expected an unprivileged Milestone x86_64 app manifest")
    if set(files) != {"apps/milestone/app.ini", "apps/milestone/milestone"}:
        raise ValueError("Expected only the executable and app.ini")
    mode, elf = files["apps/milestone/milestone"]
    ini_mode, ini = files["apps/milestone/app.ini"]
    if (not mode & 0o111 or not elf_for(elf, "x86_64") or ini_mode & 0o111 or
            fields(ini) != {"name": "Milestone", "exec": "milestone"}):
        raise ValueError("Invalid SDK app descriptor or executable")
    return files


if __name__ == "__main__":
    try:
        check(Path(sys.argv[1]).read_bytes())
    except (ValueError, OSError) as error:
        sys.exit(str(error))
