#!/usr/bin/env python3
"""Run the console credential readers with synthetic pipe and terminal input."""
import os
from pathlib import Path
import pty
import select
import subprocess
import tempfile
import termios


if not __debug__:
    raise SystemExit("Tests require assertions. Remove -O and PYTHONOPTIMIZE.")

LIB = Path(__file__).resolve().parents[1] / "user/lib/libinstall"
DRIVER = r"""
#include "password_input.h"
#include <assert.h>
#include <string.h>

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i += 2) {
        char buf[128];
        memset(buf, '!', sizeof buf);
        const char *expected = argv[i + 1];
        int len;
        if (!strcmp(argv[i], "closed")) close(0);
        if (!strcmp(argv[i], "admin"))
            len = read_input_line(0, buf, sizeof buf, INPUT_LITERAL);
        else if (!strcmp(argv[i], "login"))
            len = read_input_line(0, buf, sizeof buf, INPUT_MASKED);
        else
            len = install_prompt("> ", buf, sizeof buf,
                                 !strcmp(argv[i], "text") ? INPUT_PLAIN : INPUT_MASKED);
        if (!strcmp(expected, "<error>")) {
            assert(len < 0);
            for (size_t n = 0; n < sizeof buf; n++) assert(!buf[n]);
        } else {
            assert(len == (int)strlen(expected));
            assert(!strcmp(buf, expected));
        }
    }
}
"""


def terminal(binary, data, expected, echo):
    master, slave = pty.openpty()
    try:
        saved = termios.tcgetattr(slave)
        saved[6][termios.VMIN] = 0
        saved[6][termios.VTIME] = 1
        termios.tcsetattr(slave, termios.TCSANOW, saved)
        before = termios.tcgetattr(slave)
        with subprocess.Popen([binary, "password", expected], stdin=slave,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE) as child:
            try:
                assert select.select([child.stdout], [], [], 3)[0]
                assert os.read(child.stdout.fileno(), 2) == b"> "
                flags = termios.tcgetattr(slave)[3]
                assert not flags & (termios.ECHO | termios.ICANON | termios.ISIG)
                os.write(master, data)
                output, errors = child.communicate(timeout=3)
                assert child.returncode == 0, errors
                assert output == echo + b"\n", output
                after = termios.tcgetattr(slave)
                # macOS sets the transient PENDIN bit on return to canonical mode.
                after[3] &= ~getattr(termios, "PENDIN", 0)
                assert after == before
            finally:
                if child.poll() is None:
                    child.kill()
    finally:
        os.close(master)
        os.close(slave)


with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "password-input"
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-Wall", "-Wextra", "-Werror",
                    "-I", LIB, "-x", "c", "-", "-o", binary], input=DRIVER.encode(), check=True)

    def pipe(data, *args):
        result = subprocess.run([binary, *args], input=data, capture_output=True, timeout=3)
        assert result.returncode == 0, result.stderr
        return result.stdout

    assert pipe(b"bob\npat\x7fss\npass\n\r", "text", "bob", "password", "pass",
                "password", "pass", "password", "") == b"> \n" * 4
    for mode in ("password", "login", "admin"):
        full = "z" * 127
        pipe(full.encode() + b"\nok\n", mode, full, mode, "ok")
        pipe(full.encode() + b"more\nok\n", mode, "<error>", mode, "ok")
        pipe(b"x\x00y\nok\n", mode, "<error>", mode, "ok")
        pipe(b"partial", mode, "<error>")
        pipe(b"", mode, "<error>")
    assert pipe(b"a\bb\n", "admin", "a\bb") == b""
    assert pipe(b"a\bb\n", "login", "b") == b"*\b \b*"
    assert pipe(b"", "closed", "<error>", "admin", "<error>") == b""

    terminal(binary, b"\bab\x7fc\n", "ac", b"**\b \b*")
    terminal(binary, b"\n", "", b"")
    terminal(binary, b"x" * 128 + b"\n", "<error>", b"*" * 127)
    for cancel in (b"\x03", b"\x04"):
        terminal(binary, b"xyz" + cancel, "<error>", b"***")
    print("password input: PASS")
