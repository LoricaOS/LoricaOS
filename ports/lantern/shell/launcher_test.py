"""Exercise launcher supervision on the host with explicit process fixtures.

No browser, Lumen session or network involved. The fixtures never run in
LoricaOS and do not generate page content.
"""
from pathlib import Path
import os
import subprocess
import tempfile
import sys
import time

SHELL = """#!/bin/sh
set -eu
cd "$QA"
test "$HOME" = "$QA"
test "$LANTERN_LAUNCHED" = 1
test "$1" = "$URL"
if test "$CASE" = cancel; then exit 1; fi
while test ! -f lantern.ready && test ! -f lantern.error; do sleep 0.01; done
if test -e lantern.error; then
    test ! -e lantern.ready
    cp lantern.error observed
    exit 1
fi
cmp expected lantern.frame
echo displayed > observed
"""

VIEW = """#!/bin/sh
set -eu
cd "$QA"
test "$1" = "$URL"
test "$2" = 640
test "$3" = 400
test -d "$HOME"
test "$HOME" = "$XDG_RUNTIME_DIR"
test "$HOME" != "$QA"
test "$LD_LIBRARY_PATH" = /lib/lantern
test "$Malloc" = 1
test "$GSETTINGS_BACKEND" = memory
test ! -e lantern.frame
test ! -e lantern.error
test ! -e lantern.ready
case "$CASE" in
    view) cp expected lantern.frame ;;
    error) echo 'Network failed' > lantern.error; exit 1 ;;
    silent) exit 13 ;;
    noframe) exit 0 ;;
    signal) cp expected lantern.frame; kill -TERM $$ ;;
    cancel) while test ! -e lantern.cancel; do sleep 0.01; done
            echo cancelled > observed; exit 1 ;;
    *) exit 99 ;;
esac
"""

with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    target = root / "launcher"
    (root / "proc").mkdir()
    subprocess.run([os.environ.get("HOST_CC", "cc"), "-std=gnu11",
                    "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    f'-DLANTERN_BIN="{root}"', f'-DLANTERN_RUNTIME="{root}"',
                    f'-DLANTERN_PROC="{root}/proc"',
                    "launcher.c", "../view/frame.c", "-o", target], check=True)
    (root / "expected").write_bytes(b"process communication test")
    for filename, body in [("lantern-shell", SHELL), ("lantern-view", VIEW)]:
        path = root / filename
        path.write_text(body)
        path.chmod(0o755)

    def run(case):
        # Punctuation should reach both executables as a single literal URL.
        url = "https://example.invalid/?a=1&b='test'"
        return subprocess.run([target, url], timeout=5, cwd=root,
                              env={**os.environ, "QA":directory, "CASE":case,
                                   "URL":url, "HOME":directory},
                              capture_output=True, text=True)

    lock = root / "lantern.running"
    lock.mkdir()
    stale = root / "lantern.frame"
    stale.write_text("in use")
    busy = run("view")
    assert busy.returncode == 1 and stale.read_text() == "in use"
    assert "Cannot reserve Lantern slot" in busy.stderr and str(lock) in busy.stderr
    lock.rmdir()
    for case, result in [("view", "displayed"), ("error", "Network failed"),
                         ("silent", "Renderer exited with status 13"),
                         ("noframe", "Renderer exited without a usable frame"),
                         ("signal", "Renderer terminated by signal"),
                         ("cancel", "cancelled"), ("missing", "Cannot launch lantern-view")]:
        for suffix in ["frame", "error", "ready", "cancel"]:
            (root / ("lantern." + suffix)).write_text("old")
        if case == "missing":
            (root / "lantern-view").unlink()
        p = run(case)
        assert p.returncode == (0 if case == "view" else 1), (case, p)
        observed = root / "observed"
        assert observed.is_file() and observed.read_text().startswith(result), (case, p)
        observed.unlink()
        assert not list(root.glob("lantern.*")), (case, list(root.iterdir()))
        assert "runtime error" not in p.stderr and "Sanitizer" not in p.stderr, p.stderr
    if sys.platform.startswith("linux"):
        # Exercise actual fork/exec, view EOF, the private relaunch channel
        # and lock ownership. No process outside this fixture is signalled.
        for name in ("lantern-view", "lantern-shell"):
            path = root / name
            path.write_text(f"#!{sys.executable}\n" + """
import os, socket, struct, sys
from pathlib import Path
channel = socket.socket(fileno=int(os.environ['LANTERN_CHANNEL']))
if 'LANTERN_SUPERVISOR' in os.environ:
    launcher = socket.socket(fileno=int(os.environ['LANTERN_SUPERVISOR']))
    if os.environ['CASE'] == 'orphan':
        Path('active').touch()
        assert not launcher.recv(1)
    elif sys.argv[1].endswith('/first'):
        assert not channel.recv(1)
        launcher.sendall(struct.pack('6i',5,0,0,0,0,0) + b'https://example.org/last')
        sys.exit(75)
    else:
        assert sys.argv[1] == 'https://example.org/last'
        channel.send(b'close')
elif sys.argv[1].endswith('/first') and os.environ['CASE'] != 'orphan':
    Path('previous').write_text(os.environ['HOME'])
    sys.exit(42)
else:
    data = channel.recv(32)
    if os.environ['CASE'] != 'orphan':
        assert data == b'close'
        assert not Path('proc/97/status').exists()
        previous = Path(Path('previous').read_text())
        assert not previous.exists() and str(previous) != os.environ['HOME']
        for key in ('HOME', 'XDG_RUNTIME_DIR', 'XDG_CACHE_HOME'):
            assert os.environ[key] == os.environ['HOME'] and Path(os.environ[key]).is_dir()
        Path('last').write_text(sys.argv[1])
""")
            path.chmod(0o755)
        args = [target, "https://example.org/first"]
        env = dict(os.environ, LANTERN_INTERACTIVE="1", CASE="orphan")
        with subprocess.Popen(args, cwd=root, env=env, stderr=subprocess.PIPE) as proc:
            try:
                for _ in range(200):
                    if (root/"active").exists():
                        break
                    time.sleep(.01)
                assert (root/"active").exists() and lock.is_dir()
                assert subprocess.run(args, cwd=root, env=env, timeout=5).returncode == 1
            finally:
                proc.terminate()
                proc.communicate(timeout=5)
        assert not list(root.glob("lantern.*"))
        env["CASE"] = "restart"
        # Keep a simulated orphan alive through the view and shell exits.
        status = root / "proc/97/status"
        status.parent.mkdir()
        status.write_text("Name: WPEWebProcess\nState: S\nPPid: 1\n")
        with subprocess.Popen(args, cwd=root, env=env) as proc:
            for _ in range(200):
                if (root/"previous").exists():
                    break
                time.sleep(.01)
            time.sleep(.2)
            status.unlink()
            assert proc.wait(timeout=5) == 0
        assert (root/"last").read_text() == "https://example.org/last"
        assert not list(root.glob("lantern.*"))
print("Lantern launcher passed success, cancellation, concurrent launch and failure cases")
