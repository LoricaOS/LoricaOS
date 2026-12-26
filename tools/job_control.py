"""Shared keyboard checks for signed-in live and installed QEMU sessions."""
from functools import partial
import re
import shutil
import time


TRACE = re.compile(rb"(?m)^\[CMDLINE\] OK:[^\r\n]* proc_trace(?: |\r?$)")
EXEC = re.compile(rb"\[PROC\] exec pid=([1-9]\d*) ppid=([1-9]\d*) /bin/(sleep|cat)\r?\n")


def ready_pid(output, pipeline, console):
    """Match a new witness, never the command echo or a substitution's cat."""
    if console:
        match = re.search(rb"\nready ([1-9]\d*)\r?\n", output)
        return match[1] if match else None
    jobs = EXEC.findall(output)
    sleepers = [(pid, parent) for pid, parent, app in jobs if app == b"sleep"]
    if len(sleepers) > 1:
        raise RuntimeError("ambiguous foreground sleep")
    if not sleepers:
        return None
    pid, parent = sleepers[0]
    if re.search(rb"\[PROC\] exit pid=" + pid + rb" ", output):
        raise RuntimeError("foreground sleep already exited")
    if pipeline and not any(ppid == parent and app == b"cat" for _, ppid, app in jobs):
        return None
    return pid


def wait_pid(vm, start, probe, *, phase="foreground", timeout=4):
    """Only accept evidence after this command's Enter, not while typing."""
    deadline = time.monotonic() + timeout
    while True:
        output = vm.log.read_bytes()[start:]
        if b"PANIC" in output:
            break
        pid = probe(output)
        if pid:
            return pid
        if time.monotonic() >= deadline:
            break
        time.sleep(.1)
    raise RuntimeError(f"no fresh {phase} witness; Ctrl+C not sent")


def interrupt_started(vm, start, *, settle, pipeline=False, console=False, witness=None):
    """Interrupt a conditional witness, including after interactive prompts."""
    pid = None
    if console or TRACE.search(vm.log.read_bytes()[:start]):
        probe = partial(ready_pid, pipeline=pipeline, console=console)
        pid = wait_pid(vm, start, probe, timeout=max(12, settle + 5))
    elif witness is not None:
        pid = wait_pid(vm, start, witness)
    else:
        # Uninstrumented graphical PTYs have neither serial echo nor an
        # exec log. Preserve the allowance for these images only.
        time.sleep(settle)
    vm.offset = vm.log.stat().st_size
    vm.keys("ctrl-c")
    prefix = f"[SIGNAL] pid={pid.decode()} " if pid else ""
    executable = "/bin/stsh" if console else "/bin/sleep"
    vm.expect(prefix + executable + " killed by signal 2\r\n", 5)
    time.sleep(.35)


def interrupt(vm, name, command, *, settle=.65, console=False, witness=None):
    pipeline = command.endswith("sleep 30 | cat")
    console = console and not TRACE.search(vm.log.read_bytes())
    if console:
        # Only console output reaches serial. Keep this stage in its
        # pipeline (the marker must traverse cat). Block in the same
        # interpreter: no interval between a marker and a second exec.
        before, sleep, after = command.rpartition("sleep 30")
        if not sleep or after not in ("", " | cat"):
            raise ValueError("expected a final sleep witness")
        command = before + "stsh -c 'echo ready $$ && read x'" + after
    if "&&" in command or "||" in command:
        settle = max(settle, 2.5)
    print(f"{name}: {command}", flush=True)
    # Typing can take seconds. An unrelated background sleep may exec
    # while we're still typing, but it cannot be this command's witness.
    start = vm.line(command)
    interrupt_started(vm, start, settle=settle, pipeline=pipeline, console=console, witness=witness)


def check_terminal(vm, name, user, captures):
    def check(command):
        interrupt(vm, name, command, console=name == "console")
    check("sleep 30")
    check("test $? = 130 && sleep 30 | cat")
    # Check the last pipeline stage's status as well as command substitution.
    check(f"test $? = 130 && test $(whoami | cat) = {user} && sleep 30")
    check(f"test $(pwd) = /home/{user} && sleep 30")
    vm.keys(":whoami", "ret")
    time.sleep(.4)
    if captures:
        vm.command(f"screendump {name}.ppm")
        shutil.copyfile(vm.log.parent / f"{name}.ppm", captures / f"{name}.ppm")
    if name == "console":
        vm.expect(f"\n{user}\r", 5)
        if b"stsh:" in vm.log.read_bytes():
            raise RuntimeError("Unexpected stsh error on the console")
    print(f"{name}: PASS")


def check_session(vm, desktop, user, captures=None):
    if desktop:
        time.sleep(.45)
        vm.keys("esc", "ctrl-alt-t")
        time.sleep(.65)
        check_terminal(vm, "quick", user, captures)
        vm.keys("ctrl-alt-t", "alt-spc", ":term", "ret")
        vm.expect("[TERM] connected", 8)
        time.sleep(.65)
        check_terminal(vm, "terminal", user, captures)
    else:
        check_terminal(vm, "console", user, captures)
