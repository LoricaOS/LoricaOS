"""Exercise launcher supervision on the host with explicit process fixtures.

No browser, Lumen session or network involved. The fixtures never run in
LoricaOS and do not generate page content.
"""
from pathlib import Path
import os
import subprocess
import tempfile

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
    subprocess.run([os.environ.get("HOST_CC", "cc"), "-std=gnu11",
                    "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    f'-DLANTERN_BIN="{root}"', f'-DLANTERN_RUNTIME="{root}"',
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
    assert run("view").returncode == 1 and stale.read_text() == "in use"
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
print("Lantern launcher passed success, cancellation, concurrent launch and failure cases")
