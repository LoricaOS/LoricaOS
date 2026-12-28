#!/usr/bin/env python3
"""Exercise boot verdicts offline, including hung and short-lived VMs."""
import os
import re
from pathlib import Path
import shutil
import subprocess
import tempfile

from boot_evidence import check_boot, check_cpptest, check_pollers

TOOLS = Path(__file__).resolve().parent
FAKE_QEMU = r"""#!/bin/sh
echo $$ > vm.pid
[ "$3" = -cdrom ] && [ "$4" = "$ISO" ] || exit 2
case "$ISO" in
    *ffsmoke*) case "$*" in *"-smp 4 "*"intel-hda "*"hda-duplex"*) ;; *) exit 3 ;; esac ;;
esac
printf '%s' "$SERIAL"
printf '%s' "$DIAGNOSTIC" >&2
if [ -n "$LATE" ]; then
    sleep 0.2
    printf '%s' "$LATE"
fi
[ -z "$EXIT_EARLY" ] || exit "$EXIT_EARLY"
exec sleep 60
"""


def check(script, serial, success, *, late="", exit_early="", diagnostic="", limit=30,
          empty_clip=False):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        qemu = root / "qemu-system-x86_64"
        qemu.write_text(FAKE_QEMU)
        qemu.chmod(0o755)
        logs = root / "logs"
        logs.mkdir()
        iso = "test image.iso"
        args = [TOOLS / (script + ".sh"), iso]
        if script == "ffsmoke-test":
            # Only the wrapper runs. Keep the media and all builders offline.
            iso = "build/loricaos-ffsmoke.iso"
            tools = root / "tools"
            tools.mkdir()
            for name in ("ffsmoke-test.sh", "boot-test.sh", "boot_evidence.py"):
                shutil.copy(TOOLS / name, tools)
            for item in ("ffmpeg-install/lib/libavcodec.a", "ffsmoke-media/clip.mp4"):
                stub = root / "build" / item
                stub.parent.mkdir(parents=True)
                stub.write_text("placeholder")
            # Test both the empty placeholder left by base ISOs and a staged clip.
            if empty_clip:
                (root / "build/ffsmoke-media/clip.mp4").write_bytes(b"")
            (root / "ffmpeg").write_text('#!/bin/sh\n[ ! -s build/ffsmoke-media/clip.mp4 ] '
                                         '|| exit 1\nfor output do :; done\necho generated > "$output"\n')
            (root / "ffmpeg").chmod(0o755)
            (root / "make").write_text('#!/bin/sh\n[ "$1" = ffsmoke-iso ] && '
                                       '[ -s build/ffsmoke-media/clip.mp4 ]\n')
            (root / "make").chmod(0o755)
            args = [tools / "ffsmoke-test.sh"]
        env = dict(os.environ, PATH=tmp + ":" + os.environ["PATH"], TMPDIR=str(logs), ISO=iso,
                   SERIAL=serial, LATE=late, EXIT_EARLY=str(exit_early), DIAGNOSTIC=diagnostic,
                   QEMU_TIMEOUT=str(limit))
        # A VM that prints a verdict and hangs must be stopped before the boot deadline, even on emulated hosts.
        result = subprocess.run(["bash", *args],
                                cwd=root, env=env, capture_output=True, text=True, timeout=20)
        output = result.stdout + result.stderr
        verdict = f"[{script}] {'PASS' if success else 'FAIL'}:"
        if result.returncode != (0 if success else 1) or verdict not in output:
            raise AssertionError(f"{script} returned {result.returncode}\n{output}")
        if list(logs.iterdir()):
            raise AssertionError("serial log leaked")
        try:
            os.kill(int((root / "vm.pid").read_text()), 0)
        except ProcessLookupError:
            pass
        else:
            raise AssertionError("QEMU still running")
        return output


def reject(script, lines):
    try:
        check_boot(script, "\r\n".join(lines))
    except ValueError:
        return
    raise AssertionError(f"{script} accepted bad evidence {lines!r}")


def check_runtime_fixtures():
    with tempfile.TemporaryDirectory() as tmp:
        programs = TOOLS.parent / "user/bin"
        cpp = Path(tmp) / "cpptest"
        poll = Path(tmp) / "poll-test"
        subprocess.run(["c++", "-std=c++17", "-O2", programs / "cpptest/main.cpp",
                        "-o", cpp], check=True)
        subprocess.run(["cc", "-O2", programs / "poll-test/main.c", "-o", poll], check=True)
        for command, validate in (([cpp], check_cpptest), ([poll, "pipes"], check_pollers)):
            lines = subprocess.check_output(command, text=True, timeout=15).splitlines()
            validate("\r\n".join(["live@loricaos:~# ", *lines, "live@loricaos:~# "]))
            invalid = [lines[-1:]]
            if validate is check_pollers:
                validate("\n".join(reversed(lines)))
            else:
                invalid.append(lines[::-1])
            for i, line in enumerate(lines):
                for replacement in ([], [line, line], [line + " wrong"]):
                    invalid.append(lines[:i] + replacement + lines[i+1:])
            for bad in invalid:
                try:
                    validate("\n".join(bad))
                except ValueError:
                    continue
                raise AssertionError(f"accepted bad runtime results {bad!r}")

        # A regular file cannot contain a socket. All three children fail,
        # and the orchestrator must report failure even after reaping them.
        failed = subprocess.run([poll, "all", "cpptest/sock"], cwd=tmp, capture_output=True,
                                text=True, timeout=15)
        if failed.returncode != 1 or "[POLL-TEST] bind:" not in failed.stderr:
            raise AssertionError(failed)


if __name__ == "__main__":
    check_runtime_fixtures()
    print("C++ runtime and concurrent poll checks passed")
    common = [
        "[RNG] OK: virtio-rng mixed 64 bytes",
        "[EXT2] OK: mounted ramdisk0, 11264 blocks, 1408 inodes",
        "[CAP_POLICY] OK: anchor/protected-tree invariant holds (3 anchors)",
        "[PROF] 24 ms vigil-enter", "[PROF] 42 ms services-spawned",
    ]
    desktop = ["[CMDLINE] OK: boot=graphical quiet aegis_live=1", *common,
               "[BASTION] greeter ready", "[BASTION] autologin OK for live",
               "[LUMEN] ready", "[DOCK] ready", "[SHELL] ready"]
    server = ["[CMDLINE] OK: boot=text quiet aegis_live=1", *common,
              "[SSHD] listening on :22", "login: "]
    marker = "[PROF] 42 ms services-spawned"
    banner = " All activity is monitored and logged. Unauthorized ac"
    check_boot("servertest", "\n".join(server).replace(marker, banner + marker))
    reject("servertest", [*server, banner + marker])
    reject("servertest", [banner + marker[:-1] if line == marker else line for line in server])

    # Construct the test output independently from the guest call sites.
    source = (TOOLS.parent / "user/bin/captest/main.c").read_text()
    probes = re.findall(r'expect_(denied|allowed)\("([^"]+)",(?: (EPERM|EACCES),)?', source)
    summary = f"[CAPTEST] ALL PASS ({len(probes)}/{len(probes)})"
    codes = {"EPERM": " errno=1", "EACCES": " errno=13", "": ""}
    results = [f"[CAPTEST] {name}: PASS ({decision}){codes[error]}"
               for decision, name, error in probes]
    baseline = ["[CMDLINE] OK: boot=text quiet selftest aegis_live=1", *common,
                "[SELFTEST] running captest baseline probe",
                "[CAPTEST] start (baseline-caps probe)", *results, summary]
    omissions = 0
    for script, lines in (("ostest", desktop), ("servertest", server), ("selftest", baseline)):
        check(script, "\r\n".join(lines), True)
        for i in range(len(lines)):
            reject(script, lines[:i] + lines[i + 1:])
            omissions += 1
        reject(script, [*lines, "[PANIC] after success"])
        reject(script, [*lines, "[VFS] FAIL: late failure"])
        reject(script, [*lines, lines[-1]])
        reject(script, [*lines, "[CMDLINE] OK: boot=text quiet aegis_live=1"])

    media = ["[CMDLINE] OK: boot=text quiet ffsmoke aegis_live=1", *common,
             "[FFSMOKE] codec=h264 640x480 frames=90 rgbsum=12345 decode_ms=120",
             "[FFSMOKE] PASS",
             "[FFSMOKE] audio: codec=aac fed_ms=3000 clock_mid=2500 clock_final=3000",
             "[FFSMOKE] audio: PASS"]
    check("ffsmoke-test", "\n".join(media), True, empty_clip=True)
    check_boot("ffsmoke-test", "\n".join(media).replace("final=3000", "final=3020"))
    check("ffsmoke-test", "\n".join(media), False, late="\n[FFSMOKE] audio: FAIL\n")
    for i in range(len(media)):
        reject("ffsmoke-test", media[:i] + media[i+1:])
        omissions += 1
    for original, bad in [("frames=90", "frames=29"), ("rgbsum=12345", "rgbsum=0"),
                          ("aac", "mp3"), ("mid=2500", "mid=0"), ("final=3000", "final=200"),
                          ("final=3000", "final=2999"), ("final=3000", "final=3021"),
                          ("mid=2500", "mid=3001"),
                          ("audio: PASS", "audio: SKIP")]:
        reject("ffsmoke-test", [line.replace(original, bad) for line in media])

    screen = "\n".join(desktop) + "\n"
    for status in (0, 1):
        check("ostest", screen, False, exit_early=status)
    check("ostest", "[BASTION] greeter ready\n", False, limit=1)
    check("ostest", "", False, diagnostic=screen, limit=1)
    check("ostest", screen, False, late="Error relocating /bin/dhcp: missing socket\n")
    check("ostest", "Error loading shared library libc.so\n" + screen, False)
    if "bad ISO" not in check("ostest", "bad ISO\n", False, exit_early=1):
        raise AssertionError("lost QEMU output")
    reject("ostest", [*desktop[:-2], desktop[-1] + " soon", desktop[-2]])
    reject("ostest", [*desktop[:6], desktop[8], *desktop[6:8], *desktop[9:]])

    prompt = "\n".join(server)
    check("servertest", "\n".join(server[:-2]) + "\nlogin: [SSHD] listening on :22\r\n", True)
    if "timed out" not in check("servertest", prompt, False, limit=1):
        raise AssertionError("settling ignored boot deadline")
    reject("servertest", [*server[:-1], "autologin: live", "login: cannot read credential"])
    check("servertest", prompt, False, late="\r\n[LUMEN] compositor\n")
    check("servertest", "\n".join(baseline) + "\n" + prompt, False)

    passed = "\n".join(baseline) + "\n"
    check("selftest", passed.replace(results[0], "login: " + results[0]), True)
    check("selftest", passed.replace("(denied)", "(allowed)", 1), False)
    check("selftest", passed.replace("errno=13", "errno=2", 1), False)
    check("selftest", passed, False, late="[CAPTEST] FAIL (1/2)\n")
    check("selftest", "[SELFTEST] FAIL: could not exec /bin/captest\n", False)
    for wrong in ([summary], [summary, *baseline[:-1]], [*baseline[:-1], summary + " skipped"],
                  [*baseline[:-1], results[0], summary], [*baseline, results[0]],
                  [*baseline[:-1], "[CAPTEST] ALL PASS (0/0)"]):
        reject("selftest", wrong)
    print(f"boot harness: {omissions} single omissions rejected, profile and VM lifecycle checks passed")
