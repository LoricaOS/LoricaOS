"""Shared QEMU console/monitor driver for the image tests."""
import contextlib
import signal
import socket
import subprocess
import time


class Guest:
    def __init__(self, monitor, log, pid, *, started=None, process=None):
        self.monitor = monitor
        self.log = log
        self.pid = pid
        self._process = process
        self.offset = 0
        self.started = started
        self.poll_interval = .15

    def power_cut(self):
        """Kill and reap this guest without a monitor quit or guest shutdown."""
        self._process.kill()
        if self._process.wait(timeout=15) != -signal.SIGKILL:
            raise RuntimeError("QEMU exited without the requested SIGKILL")

    def expect(self, text, timeout=150):
        until = time.monotonic() + timeout
        while time.monotonic() < until:
            output = self.log.read_bytes()
            index = output.find(text.encode(), self.offset)
            if index >= 0:
                self.offset = index + len(text)
                return
            if b"PANIC" in output or b"[INSTALLER] error=" in output:
                break
            time.sleep(self.poll_interval)
        raise RuntimeError(f"Guest did not reach {text!r}:\n{output[-1200:].decode(errors='replace')}")

    def read_prompt(self):
        response = bytearray()
        while not response.endswith(b"(qemu) "):
            chunk = self.monitor.recv(8192)
            if not chunk:
                raise RuntimeError("QEMU monitor disconnected")
            response.extend(chunk)
        return bytes(response)

    def command(self, command):
        self.monitor.sendall((command + "\n").encode())
        return self.read_prompt()

    def keys(self, *keys):
        for key in keys:
            for code in (key[1:] if key.startswith(":") else [key]):
                reply = self.command(f"sendkey {code} 35")
                # HMP echoes the command and returns to its prompt even on
                # error. Don't print the echo: this may be password input.
                if len(reply.splitlines()) > 2:
                    raise RuntimeError("QEMU reported a sendkey diagnostic")
                time.sleep(.10)

    def line(self, text):
        """Type a command and return the serial offset just before Enter."""
        codes = {" ": "spc", "$": "shift-4", "?": "shift-slash", "=": "equal",
                 "&": "shift-7", "|": "shift-backslash", "(": "shift-9", ")": "shift-0",
                 "/": "slash", ".": "dot", "-": "minus", ">": "shift-dot",
                 "<": "shift-comma", "'": "apostrophe"}
        self.keys(*(codes.get(c, c) for c in text))
        start = self.log.stat().st_size
        self.keys("ret")
        return start


@contextlib.contextmanager
def qemu(directory, name, options, *, stderr=None, power=False, ram_mib=1536, cpus=2,
         accel=None):
    """Run in a fresh per-test directory. The caller supplies all boot media."""
    acceleration = ["-accel", accel] if accel else []
    command = ["qemu-system-x86_64", "-machine", "q35", *acceleration,
               "-cpu", "host" if accel == "kvm" else "max",
               "-m", f"{ram_mib}M", "-smp", str(cpus), "-vga", "std", "-nic", "none",
               "-object", "rng-random,id=rng0,filename=/dev/urandom",
               "-device", "virtio-rng-pci,rng=rng0", *options]
    with machine(directory, name, command, stderr=stderr, power=power) as (vm, _):
        yield vm


@contextlib.contextmanager
def machine(directory, name, command, *, serial=False, stderr=None, power=False):
    """Optionally expose serial input on machines without a PS/2 keyboard."""
    log = directory / (name + ".log")
    # A later boot of the same disk must not satisfy expects from an earlier one.
    log.write_bytes(b"")
    # Power tests observe guest RESET and SHUTDOWN via a separate QMP
    # channel. Keep the VM paused after S5 until the observer has evidence.
    lifecycle = (["-no-shutdown", "-qmp", "unix:power,server=on,wait=off"]
                 if power else ["-no-reboot"])
    command = [*command, "-display", "none", *lifecycle,
               "-monitor", "unix:monitor,server=on,wait=off",
               "-serial", "stdio" if serial else "file:" + log.name]
    with log.open("ab") as output:
        started = time.monotonic()
        process = subprocess.Popen(command, cwd=directory, stderr=stderr,
                                   stdin=subprocess.PIPE if serial else subprocess.DEVNULL,
                                   stdout=output if serial else None)
    try:
        with socket.socket(socket.AF_UNIX) as monitor:
            monitor.settimeout(5)
            for _ in range(100):
                try:
                    # Relative sockets also work on macOS with a long TMPDIR.
                    with contextlib.chdir(directory):
                        monitor.connect("monitor")
                    break
                except (FileNotFoundError, ConnectionRefusedError):
                    if process.poll() is not None:
                        raise RuntimeError("QEMU failed to start")
                    time.sleep(.05)
            else:
                raise RuntimeError("QEMU monitor did not start")
            vm = Guest(monitor, log, process.pid, started=started, process=process)
            vm.read_prompt()
            yield vm, process.stdin
            if process.returncode is None:  # power_cut already reaped its process
                monitor.sendall(b"quit\n")
                process.wait(timeout=15)
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        if process.stdin:
            process.stdin.close()
