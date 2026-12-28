#!/usr/bin/env python3
"""Install a disposable x86-64 server and check two accounts across cold boots.

Requires Python 3.11+, qemu-system-x86_64, e2fsck, debugfs and an OVMF pair.
No network, existing disk, host accounts or caller-supplied passwords.
"""
import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import sys
import tempfile
import time

from catalog_guest import file_bytes
from job_control import interrupt
from qemu_guest import Guest


installer = runpy.run_path(str(Path(__file__).with_name("test-installer.py")))
# Setup creates only river (0:0); useradd allocates its first private group at 1000.
PRIMARY, SECONDARY = "river", "reed"
ACCOUNTS = {PRIMARY: 0, SECONDARY: 1000}
PASSWORDS = {PRIMARY: "testpass", SECONDARY: "reedtest"}
MARKER = "session.txt"
# The ext2 driver reports successful syncs on the same serial console as stsh.
FLUSH = re.compile(r"(?:\[cpu\d+ t\d+\.\d+\] )?\[EXT2\] sync: flushed \d+ dirty blocks")
PROCESS = re.compile(r"\[cpu\d+ t\d+\.\d+\] \[PROC\] (?:exec|exit|fork|spawn) pid=\d+ ppid=\d+ /\S+")


def check_boot(log):
    # Guest.expect can match the final prompt just before a fatal diagnostic.
    # Read the entire stopped guest's log before the next boot reuses it.
    output = log.read_bytes()
    for marker in (b"PANIC", b"[INSTALLER] error=", b"Login incorrect", b"[VIGIL-ERROR] getty:"):
        if marker in output:
            raise RuntimeError(f"{log.name}: guest reported {marker.decode()}")


def result(vm, user, expected):
    """Only accept complete output lines after Enter, never stsh editor redraws."""
    start = vm.offset
    vm.expect(f"\n{user}@loricaos:~", 45)
    block = vm.log.read_bytes()[start:vm.offset].decode(errors="replace")
    lines = block.replace("\r", "").split("\n")[1:-1]
    lines = [line for line in lines if not FLUSH.fullmatch(line) and not PROCESS.fullmatch(line)]
    if lines != [*expected, "ok"]:
        raise RuntimeError(f"{user}: expected {expected} and successful completion, got {lines}")
    return lines


def provision(vm):
    # Use the normal admin challenge. Setup's synthetic admin value defaults
    # to the primary login value; the secondary has a different test value.
    vm.offset = vm.log.stat().st_size
    vm.line(f"useradd {SECONDARY} && echo ok")
    vm.expect("admin password:", 20)
    vm.keys(":" + PASSWORDS[PRIMARY], "ret")
    for prompt in ("New password:", "Retype password:"):
        vm.expect(prompt, 30)
        vm.keys(":" + PASSWORDS[SECONDARY], "ret")
    result(vm, PRIMARY, [f"useradd: created '{SECONDARY}' (uid {ACCOUNTS[SECONDARY]}) with home"])


def observe(vm, user, create):
    # Both accounts use the same relative name, not a host-chosen absolute path.
    marker = user + "-note"
    operation = f"echo {marker} > {MARKER} && sync" if create else f"cat {MARKER}"
    vm.offset = vm.log.stat().st_size
    vm.line(f"whoami && pwd && {operation} && echo ok")
    expected = [user, f"/home/{user}"]
    if not create:
        expected.append(marker)
    lines = result(vm, user, expected)
    print(f"console: whoami={lines[0]} pwd={lines[1]}",
          "marker synced" if create else f"cold marker={lines[2]}", flush=True)


def jobs(vm, user, surface):
    """Only use fresh files on a newly provisioned, disposable installation."""
    print(f"{user}: testing {surface}", flush=True)
    vm.offset = vm.log.stat().st_size
    vm.line(f"echo $$ > {surface}.pid")
    vm.line(f"caps > {surface}.caps")
    vm.line(f"stsh -c 'echo $$' > {surface}.child")
    vm.line(f"stsh -c caps > {surface}.fresh")
    if surface == "console":
        vm.line("vigictl status > console.services")
    vm.line(f"whoami | cat > {surface}.user")
    vm.line(f"pwd > {surface}.cwd")
    vm.line(f"cat <<end | cat > {surface}.here")
    vm.line("literal $x")
    vm.line("end")
    vm.line(f"echo finished > {surface}.bg &")
    time.sleep(.5)
    # Even on a graphical PTY a real foreground interrupt reaches serial.
    vm.offset = vm.log.stat().st_size
    interrupt(vm, surface, f"test $(cat {surface}.bg) = finished && sleep 30 | cat",
              console=surface == "console")
    interrupt(vm, surface, "test $? = 130 && sync && sleep 30", settle=1.2,
              console=surface == "console")
    vm.line(f"echo $? > {surface}.status && sync")
    time.sleep(.8)


def check_jobs(image, user, surface):
    def read(suffix):
        name = f"home/{user}/{surface}.{suffix}"
        check_owner(image, user, "/" + name)
        return file_bytes(image, name)

    shell, child = job_evidence(read, user, surface)
    print(f"{user}: {surface} shell={shell}, child={child}, capabilities and job files verified")


def job_evidence(read, user, surface):
    expected = {"user": user, "cwd": "/home/" + user, "here": "literal $x",
                "bg": "finished", "status": "130"}
    for suffix, text in expected.items():
        if read(suffix) != (text + "\n").encode():
            raise RuntimeError(f"{user}: bad {surface}.{suffix}")
    shell, child = int(read("pid")), int(read("child"))
    if min(shell, child) <= 1 or shell == child:
        raise RuntimeError("expected distinct shell and child PIDs")
    base = b"VFS_OPEN(r) VFS_WRITE(w) VFS_READ(r) IPC(r) THREAD_CREATE(r)".split()
    login = b"CAP_DELEGATE(rwx) CAP_QUERY(rwx) PROC_READ(rwx)".split()
    for suffix, extra in (("fresh", []), ("caps", login if surface == "console" else [])):
        if sorted(read(suffix).split()) != sorted(base + extra):
            raise RuntimeError(f"{user}: unexpected {surface}.{suffix} capability report")
    if surface == "console":
        pids = re.findall(rb"^getty\s+Running\s+(\d+)\b", read("services"), re.M)
        if pids != [str(shell).encode()]:
            raise RuntimeError("login shell is not the supervised getty process")
    return shell, child


def sessions(work, args, *, create, exercise_jobs=False):
    with installer["boot"](work, args, False) as vm:
        installer["sign_in"](vm, args, "vblk0", PASSWORDS[PRIMARY])
        vm.expect(f"\n{PRIMARY}@loricaos:~", 20)
        if create:
            provision(vm)
        observe(vm, PRIMARY, create)
        if exercise_jobs:
            jobs(vm, PRIMARY, "console")

        # Wait for a new getty and the newly authenticated shell, not a
        # prompt (or a whoami/pwd answer) from the preceding login.
        vm.offset = vm.log.stat().st_size
        vm.line("exit")
        vm.expect("\nlogin: ", 30)
        vm.keys(":" + SECONDARY, "ret")
        vm.expect("password:", 10)
        for char in PASSWORDS[SECONDARY]:
            vm.keys(":" + char)
            vm.expect("*", 10)
        vm.keys("ret")
        vm.expect("\033[2J\033[H", 60)
        vm.expect("[STSH] ready", 30)
        vm.expect(f"\n{SECONDARY}@loricaos:~", 20)
        observe(vm, SECONDARY, create)
        if exercise_jobs:
            jobs(vm, SECONDARY, "console")
    check_boot(vm.log)


def check_owner(image, user, path, kind="regular"):
    uid = ACCOUNTS[user]
    info = subprocess.check_output(
        ["debugfs", "-R", "stat " + path, image], text=True, stderr=subprocess.STDOUT,
        env=dict(os.environ, LC_ALL="C", DEBUGFS_PAGER="cat"))
    if not (re.search(rf"Type:\s+{kind}\b", info) and
            re.search(rf"User:\s+{uid}\s+Group:\s+{uid}\b", info)):
        raise RuntimeError(f"expected {path} ({kind}) owned by {uid}:{uid}:\n{info}")


def check_accounts(image):
    """Read only the stopped disk's checked partition copy, never its credentials."""
    rows = file_bytes(image, "etc/passwd").decode().splitlines()
    for user, uid in ACCOUNTS.items():
        home = "/home/" + user
        row = f"{user}:x:{uid}:{uid}:{user}:{home}:/bin/stsh"
        if [line for line in rows if line.startswith(user + ":")] != [row]:
            raise RuntimeError(f"expected one installed account record: {row}")
        for path, kind in ((home, "directory"), (home + "/Pictures", "directory"),
                           (home + "/" + MARKER, "regular")):
            check_owner(image, user, path, kind)
        marker = file_bytes(image, f"home/{user}/{MARKER}")
        if marker != f"{user}-note\n".encode():
            raise RuntimeError(f"{home}/{MARKER}: wrong marker bytes {marker!r}")
        print(f"disk: {home} owner={uid}:{uid} {MARKER}={marker!r}", flush=True)


@contextmanager
def installed_primary(iso, code, variables, *, desktop=False, captures=None, journal=False):
    """Yield a private, stopped Setup installation before its first disk boot."""
    if not __debug__ or sys.version_info < (3, 11):
        raise SystemExit("Use Python 3.11+ without -O: installer assertions are required")
    for path in (iso, code, variables):
        if not path.is_file() or not path.stat().st_size:
            raise SystemExit(f"Expected a nonempty regular ISO or firmware file: {path}")
    for program in ("qemu-system-x86_64", "e2fsck", "debugfs"):
        if not shutil.which(program):
            raise SystemExit(f"Missing prerequisite on PATH: {program}")
    args = argparse.Namespace(iso=iso, desktop=desktop, session=False, lifecycle=False,
                              nvme4k=False, encrypted=False, journal=journal, captures=captures)
    with tempfile.TemporaryDirectory(prefix="lorica-accounts-") as tmp:
        work = Path(tmp)
        disk = work / "disk.raw"
        with disk.open("xb") as target:
            target.truncate(192 << 20)
        shutil.copyfile(code, work / "code.fd")
        shutil.copyfile(variables, work / "vars.fd")
        untouched = {disk: installer["digest"](disk)}
        try:
            with installer["boot"](work, args, True) as vm:
                installer["install"](vm, args, "vblk0", untouched)
            check_boot(vm.log)
            installer["check_disk"](work, disk, 512, False, desktop)
            yield work, args
        finally:
            if captures:
                for log in work.glob("*.log"):
                    shutil.copyfile(log, captures / log.name)


def inject(work, files, *, executables=()):
    """Install test-only bytes in the stopped, checked installed_primary copy."""
    image = work / "root.ext2"

    def edit(command):
        return subprocess.check_output(["debugfs", "-w", "-R", command, image], cwd=work,
                                       stderr=subprocess.STDOUT, text=True,
                                       env=dict(os.environ, LC_ALL="C", DEBUGFS_PAGER="cat"))

    directories = set()
    for dest, data in files.items():
        for parent in reversed(Path(dest).parents):
            if parent.parts and parent not in directories:
                # debugfs 1.47.4 can allocate an orphan even on EEXIST.
                stat = edit("stat /" + str(parent))
                if "File not found" in stat:
                    edit("mkdir /" + str(parent))
                    stat = edit("stat /" + str(parent))
                if not re.search(r"Type:\s+directory\b", stat):
                    raise RuntimeError(f"bad test payload directory: {parent}: {stat}")
                directories.add(parent)
        (work / "payload").write_bytes(data)
        if file_bytes(image, dest) is not None:
            edit("rm /" + dest)
        edit("write payload /" + dest)
        if dest in executables:
            edit(f"set_inode_field /{dest} mode 0100755")
        if file_bytes(image, dest) != data:
            raise RuntimeError(f"test payload readback failed: {dest}")
    subprocess.run(["e2fsck", "-fn", image], check=True)
    with (work / "disk.raw").open("r+b") as disk, image.open("rb") as src:
        disk.seek(9 << 20)  # installer.check_disk verified the partition start
        shutil.copyfileobj(src, disk)


@contextmanager
def installed_accounts(iso, code, variables):
    """Yield (work, installer arguments) with a stopped, provisioned private disk."""
    with installed_primary(iso, code, variables) as (work, args):
        sessions(work, args, create=True)
        check_accounts(installer["check_disk"](work, work / "disk.raw", 512, False, False))
        yield work, args


def host_check():
    """Check serial evidence boundaries only; this is not a guest pass."""
    with tempfile.TemporaryDirectory() as tmp:
        log = Path(tmp) / "console.log"
        vm = Guest(None, log, None)
        fresh = (b"\rreed@loricaos:~$ whoami\r\n[cpu0 t2.17] [PROC] exec pid=5 ppid=3 /bin/whoami\r\n"
                 b"reed\r\n/home/reed\r\n"
                 b"[cpu0 t14.16] [EXT2] sync: flushed 13 dirty blocks\r\nok\r\nreed@loricaos:~$ ")
        log.write_bytes(fresh)
        result(vm, SECONDARY, ["reed", "/home/reed"])
        check_boot(log)
        log.write_bytes(fresh + b"[PANIC] after the final prompt")
        try:
            check_boot(log)
        except RuntimeError:
            pass
        else:
            raise AssertionError("accepted a panic after the final prompt")
        for bad in (b"echo reed\r\n/home/reed\r\nok", b"\nriver\n/home/river\nok",
                    b"\nreed\n/home/reed\n[EXT2] sync: error\nok",
                    b"\nreed\n/home/reed\n[cpu0 t2.17] [PROC] WARN: bad wait\nok",
                    b"\nreed\n/home/reed"):
            vm.offset = len(fresh)
            log.write_bytes(fresh + bad + b"\r\nreed@loricaos:~$ ")
            try:
                result(vm, SECONDARY, ["reed", "/home/reed"])
            except RuntimeError:
                continue
            raise AssertionError("accepted echoed, stale or incomplete output")
    base = b"VFS_OPEN(r) VFS_WRITE(w) VFS_READ(r) IPC(r) THREAD_CREATE(r)\n"
    files = {"user": b"reed\n", "cwd": b"/home/reed\n", "here": b"literal $x\n",
             "bg": b"finished\n", "status": b"130\n", "pid": b"33\n", "child": b"39\n",
             "fresh": base, "caps": base.strip() + b" CAP_DELEGATE(rwx) CAP_QUERY(rwx) PROC_READ(rwx)\n",
             "services": b"getty    Running   33  1  -\n"}
    job_evidence(files.__getitem__, SECONDARY, "console")
    job_evidence((files | {"caps": base}).__getitem__, SECONDARY, "quick")
    for suffix, bad in (("here", b"literal \n"), ("status", b"0\n"), ("child", b"33\n"),
                        ("fresh", files["caps"]), ("services", b"getty Running 38 1 -\n")):
        try:
            job_evidence((files | {suffix: bad}).__getitem__, SECONDARY, "console")
        except RuntimeError:
            continue
        raise AssertionError("accepted invalid job evidence: " + suffix)
    print("host check: fresh console and job evidence only (no VM run)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", nargs="?", type=Path, help="LoricaOS live server ISO")
    parser.add_argument("--code", type=Path, default="/usr/share/OVMF/OVMF_CODE_4M.fd")
    parser.add_argument("--vars", type=Path, default="/usr/share/OVMF/OVMF_VARS_4M.fd")
    parser.add_argument("--host-check", action="store_true", help="test serial matching without QEMU")
    parser.add_argument("--jobs", action="store_true", help="compare login and fresh shells on the second boot")
    options = parser.parse_args()
    if options.host_check:
        if options.iso:
            parser.error("--host-check does not boot an ISO")
        host_check()
    elif not options.iso:
        parser.error("provide a server ISO or use --host-check")
    else:
        with installed_accounts(options.iso, options.code, options.vars) as (work, args):
            sessions(work, args, create=False, exercise_jobs=options.jobs)
            image = installer["check_disk"](work, work / "disk.raw", 512, False, False)
            check_accounts(image)
            if options.jobs:
                for user in ACCOUNTS:
                    check_jobs(image, user, "console")
        print("PASS: two installed server accounts, cold console logins and separate homes")
