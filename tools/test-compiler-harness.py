#!/usr/bin/env python3
"""Exercise the compiler boot wrappers with local stand-ins for builders and QEMU."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

TOOLS = Path(__file__).resolve().parent
BOOT = """[CMDLINE] OK: boot=text quiet {} aegis_live=1
[EXT2] OK: mounted ramdisk0, 65536 blocks, 8192 inodes
[CAP_POLICY] OK: anchor/protected-tree invariant holds (3 anchors)
[RNG] OK: virtio-rng mixed 32 bytes
[PROF] 10 ms vigil-enter
[PROF] 12 ms services-spawned
"""
TCC = """[TCCTEST] compiling on Aegis with tcc
[TCCTEST] compiled; running the tcc-built binary:
TCC_ON_AEGIS_OK sum=55
"""
SELFHOST = """[SELFHOST] make + tcc building a real libc program on Aegis
tcc -c main.c -o main.o
tcc -c util.c -o util.o
tcc -static main.o util.o -o hello
SELFHOST_OK make+tcc built this on Aegis: sum=55
"""


def exercise(script, mode, steps, error):
    with tempfile.TemporaryDirectory() as tmp:
        tools = Path(tmp) / "tools"
        tools.mkdir()
        for name in (script + ".sh", "boot-test.sh", "boot_evidence.py"):
            shutil.copy(TOOLS / name, tools)
        builders = ["build-tcc.sh", "make", script.replace("-test", "-iso.sh")]
        if script == "self-host-test":
            builders.append("build-make.sh")
        for name in builders:
            path = tools / name
            path.write_text('#!/bin/sh\n[ "${0##*/}" != "$FAIL_BUILD" ] || exit 42\n')
            path.chmod(0o755)
        qemu = tools / "qemu-system-x86_64"
        qemu.write_text("""#!/bin/sh
[ "$3" = -cdrom ] && [ "$4" = "$ISO" ] || exit 2
printf '%s' "$SERIAL"
[ "$EARLY" = 0 ] || exit 1
exec sleep 30
""")
        qemu.chmod(0o755)

        iso = "build/loricaos-tcc.iso" if mode == "tcctest" else "build/loricaos-selfhost.iso"

        def check(serial, expected=1, *, fail="", early=False):
            env = dict(os.environ, PATH=str(tools) + ":" + os.environ["PATH"],
                       ISO=iso, FAIL_BUILD=fail, EARLY=str(int(early)),
                       SERIAL=serial.replace("\n", "\r\n"), QEMU_TIMEOUT="3")
            run = subprocess.run(["bash", tools / (script + ".sh")], cwd=tmp, env=env,
                                 text=True, capture_output=True, timeout=10)
            output = run.stdout + run.stderr
            passed = f"[{script}] PASS:" in output
            if run.returncode != expected or passed != (expected == 0):
                raise AssertionError((script, serial, fail, expected, run.returncode, output))

        boot = BOOT.format(mode)
        good = boot + "login: " + steps
        check(good, 0)
        for builder in builders:
            check(good, 42, fail=builder)
        check(good, early=True)
        check(good + error + "\n")
        check(boot + steps.splitlines()[-1] + "\n")
        check(good.replace("sum=55", "sum=54"))
        check(good + steps.splitlines()[-1].replace("sum=55", "sum=54") + "\n")
        check(boot + "\n".join(reversed(steps.splitlines())) + "\n")


if __name__ == "__main__":
    exercise("tcc-test", "tcctest", TCC, "[TCCTEST] compile FAILED")
    exercise("self-host-test", "selfhost", SELFHOST, "make: *** [hello] Error 1")
    print("compiler boot harness: PASS")
