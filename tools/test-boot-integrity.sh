#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Every slot gets distinct bytes. Swapping the ESP and rootfs digest or
# silently reusing the active kernel digest for recovery must be visible.
for item in kernel rootfs esp fw previous recovery; do
    printf '%s\n' "$item" > "$tmp/$item"
    tools/blake2b.sh "$tmp/$item" > "$tmp/$item.hash"
done
python3 - "$tmp" <<'PY'
import hashlib
import os
from pathlib import Path
import subprocess
import sys

tmp = Path(sys.argv[1])
env = os.environ.copy()
files = {"kernel": "aegis.elf", "rootfs": "rootfs.img", "esp": "esp.img",
         "fw": "iwlwifi.ucode", "previous": "aegis.old", "recovery": "recovery.img"}
paths = {}
for key, name in files.items():
    digest = hashlib.blake2b((tmp / key).read_bytes()).hexdigest()
    if (tmp / (key + ".hash")).read_text().strip() != digest:
        raise AssertionError(f"incorrect digest for {name}")
    var = "OLD_KERNEL" if key == "previous" else key.upper()
    env[var + "_HASH"] = digest
    label = "path" if key in ("kernel", "previous") else "module_path"
    paths[key] = f"{label}: boot():/boot/{name}#{digest}"


def check(mode, firmware, expected):
    config = subprocess.check_output(["sh", "tools/gen-limine-conf.sh", mode],
                                     env=dict(env, WITH_FW=str(firmware)), text=True)
    lines = [line.strip() for line in config.splitlines() if line and line[0] not in "#/"]
    policy = ["editor_enabled: no", "hash_mismatch_panic: yes", "measured_boot: yes"]
    wanted = ["timeout: " + ("3" if "installed" in mode else "0"), *policy]
    for slots, options in expected:
        wanted += ["protocol: limine", *(paths[s] for s in slots), "cmdline: " + options]
    if lines != wanted:
        raise AssertionError(f"{mode} with firmware={firmware} generated incorrect entries\n{config}")


live = ["kernel", "rootfs", "esp"]
for mode, token in [("test", ""), ("server", ""), ("selftest", "selftest "),
                    ("migration", "vfork_stress ")]:
    check(mode, 0, [(live, f"boot=text quiet {token}aegis_live=1")])
check("live", 1, [(live + ["fw"], arg + " aegis_live=1") for arg in
                  ("boot=graphical quiet", "boot=text quiet", "boot=text", "boot=graphical greeter_diag")])
check("server-installed", 0, [(["kernel"], "quiet"), (["previous"], "boot=text"),
                              (["previous", "recovery"], "recovery")])
print("boot integrity: exact live, server, test and recovery entries passed")
PY
