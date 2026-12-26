#!/usr/bin/env python3
"""Run the IPv4 profile tests against a disposable, private directory."""
from pathlib import Path
import subprocess
import tempfile


def run():
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp) / "profile"
        store = Path(tmp) / "store"
        store.mkdir()
        subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", "-fno-sanitize-recover=all",
                        Path(__file__).resolve().with_suffix(".c"), "-o", binary],
                       check=True, cwd=tmp)
        subprocess.run([binary], cwd=store, check=True)
        files = sorted(p.name for p in store.iterdir())
        if files != ["network-000000000001.conf", "network-525400abcdef.conf"]:
            raise AssertionError(f"unexpected profile files: {files}")
    print("Network profiles: PASS (IPv4 validation, MAC isolation, records, atomic updates)")


if __name__ == "__main__":
    run()
