"""Validate complete guest serial records independently of the test programs."""
from pathlib import Path
import re
import sys


# Aegis uses EPERM (1) for capability denials and EACCES (13) for the
# identity change and shadow file. ENOENT and ENOSYS are test failures.
ALLOWED = ("setuid-noop", "herald-db-readable")
DENIED = {
    "setuid-foreign": 13, "sethostname-power": 1, "socket-inet": 1, "open-shadow": 13,
    "create-in-bin": 1, "create-in-sbin": 1, "create-in-etc-aegis": 1,
    "herald-state-create": 1, "herald-db-write": 1, "herald-db-unlink": 1,
    "herald-db-rename": 1, "herald-db-hardlink": 1, "herald-state-symlink": 1,
    "herald-pending-forge": 1, "fb-flush": 1, "blkdev-list": 1,
}


def check_captest(text):
    expected = {f"{name}: PASS (allowed)" for name in ALLOWED}
    expected.update(f"{name}: PASS (denied) errno={code}" for name, code in DENIED.items())
    total = len(expected)
    records = []
    for line in text.splitlines():
        if "[CAPTEST]" in line:
            # getty can leave its banner or login prompt mid-line. Require
            # the entire tagged record and reject two tags on one line.
            prefix, _, record = line.partition("[CAPTEST] ")
            if not record or "[CAPTEST]" in prefix + record:
                raise ValueError(f"malformed result {line!r}")
            records.append(record)
    if not records or records[0] != "start (baseline-caps probe)":
        raise ValueError("missing captest start")
    if records[-1] != f"ALL PASS ({total}/{total})":
        raise ValueError("missing or incorrect final captest verdict")
    for result in records[1:-1]:
        if result not in expected:
            raise ValueError(f"unexpected or duplicate result {result!r}")
        expected.remove(result)
    if expected:
        raise ValueError("missing captest results " + ", ".join(sorted(expected)))


def check_cpptest(text):
    records = [line.rstrip() for line in text.splitlines()
               if line.startswith(("vec:", "poly:", "caught:", "doubled:", "CPPTEST_"))]
    if records != ["vec: item0 item1 item2 item3 item4", "poly: circle",
                   "caught: negative", "doubled: 42", "CPPTEST_OK"]:
        raise ValueError(f"unexpected C++ runtime results {records!r}")


def check_pollers(text):
    records = [line for line in text.splitlines() if "[POLL-TEST]" in line]
    if sorted(records) != ["[POLL-TEST] got: A", "[POLL-TEST] got: B"]:
        raise ValueError(f"unexpected concurrent poll results {records!r}")


def check_media(lines):
    records = [line.partition("[FFSMOKE] ")[2] for line in lines if "[FFSMOKE]" in line]
    if len(records) != 4 or records[1] != "PASS" or records[3] != "audio: PASS":
        raise ValueError("incomplete or contradictory media results")
    video = re.fullmatch(r"codec=h264 [1-9]\d*x[1-9]\d* frames=(\d+) rgbsum=[1-9]\d* decode_ms=\d+",
                         records[0])
    # The guest runs the pixel conversion on the thirtieth frame.
    if not video or int(video[1]) < 30:
        raise ValueError(f"missing H.264 conversion evidence {records[0]!r}")
    audio = re.fullmatch(r"audio: codec=aac fed_ms=(\d+) clock_mid=(\d+) clock_final=(\d+)",
                         records[2])
    if not audio:
        raise ValueError(f"missing AAC clock evidence {records[2]!r}")
    fed, mid, final = map(int, audio.groups())
    # Aegis 1.6 can include two 100 Hz ticks of trailing DMA silence.
    if fed < 500 or not 0 < mid <= final or not fed <= final <= fed + 20:
        raise ValueError(f"short playback or invalid audio clock {records[2]!r}")


def check_boot(profile, text):
    lines = text.splitlines()

    def once(pattern):
        hits = [i for i, line in enumerate(lines) if re.fullmatch(pattern, line)]
        if len(hits) != 1:
            raise ValueError(f"expected one {pattern!r}, got {len(hits)}")
        return hits[0]

    for line in lines:
        if re.search(r"\[PANIC\]|EARLY FAULT|\] FAIL|Error loading shared library|"
                     r"Error relocating |\[CAP_POLICY\] WARN: (granting|dynamic) anchor", line):
            raise ValueError(line)
    modes = {"ostest": "graphical quiet", "servertest": "text quiet",
             "selftest": "text quiet selftest", "ffsmoke-test": "text quiet ffsmoke",
             "tcc-test": "text quiet tcctest",
             "self-host-test": "text quiet selfhost"}
    once(r"\[CMDLINE\] .*")
    cmd = once(r"\[CMDLINE\] OK: boot=" + modes[profile] + " aegis_live=1")
    disk = once(r"\[EXT2\] OK: mounted ramdisk0, [1-9]\d* blocks, [1-9]\d* inodes")
    anchors = once(r"\[CAP_POLICY\] OK: anchor/protected-tree invariant holds \(3 anchors\)")
    rng = once(r"\[RNG\] OK: virtio-rng mixed [1-9]\d* bytes")
    init = once(r"\[PROF\] \d+ ms vigil-enter")
    # Login can start printing the banner before Vigil records the last
    # spawn. The serial console may append the complete marker mid-line.
    spawned = once(r"[^\[\]]*\[PROF\] \d+ ms services-spawned")
    if not (cmd < disk < anchors < init < spawned and cmd < rng < init):
        raise ValueError("invalid kernel and Vigil startup order")
    if profile != "selftest" and re.search(r"\[(?:SELFTEST|CAPTEST)\]", text):
        raise ValueError("unexpected selftest boot")
    if profile == "ostest":
        greeter = once(r"\[BASTION\] greeter ready")
        session = once(r"\[BASTION\] autologin OK for live")
        lumen = once(r"\[LUMEN\] ready")
        dock = once(r"\[DOCK\] ready")
        shell = once(r"\[SHELL\] ready")
        if not init < greeter < session < lumen < min(dock, shell):
            raise ValueError("invalid desktop startup order")
    else:
        if re.search(r"\[(?:LUMEN(?:-SRV)?|BASTION|SHELL|DOCK)\]|greeter ready", text):
            raise ValueError("graphical stack on text boot")
        if profile == "servertest":
            login = once(r"login: (?:\[[A-Za-z0-9_-]+\].*)?")
            ssh = once(r".*\[SSHD\] listening on :22")
            if min(login, ssh) <= init:
                raise ValueError("server readiness before Vigil")
        elif profile == "selftest":
            launch = once(r".*\[SELFTEST\] running captest baseline probe")
            start = once(r".*\[CAPTEST\] start \(baseline-caps probe\)")
            if not init < launch < start:
                raise ValueError("captest did not follow its launcher")
            check_captest(text)
        elif profile == "ffsmoke-test":
            check_media(lines[init+1:])
        else:
            steps = (
                ["[TCCTEST] compiling on Aegis with tcc",
                 "[TCCTEST] compiled; running the tcc-built binary:",
                 "TCC_ON_AEGIS_OK sum=55"]
                if profile == "tcc-test" else
                ["[SELFHOST] make + tcc building a real libc program on Aegis",
                 "tcc -c main.c -o main.o", "tcc -c util.c -o util.o",
                 "tcc -static main.o util.o -o hello",
                 "SELFHOST_OK make+tcc built this on Aegis: sum=55"]
            )
            once(r".*(?:TCC_ON_AEGIS_OK|SELFHOST_OK).*")
            previous = init
            for step in steps:
                index = once(r"(?:login: )?" + re.escape(step))
                if index <= previous:
                    raise ValueError(f"compiler steps out of order at {step!r}")
                previous = index


if __name__ == "__main__":
    try:
        check_boot(sys.argv[1], Path(sys.argv[2]).read_text(errors="replace"))
    except ValueError as error:
        sys.exit(str(error))
