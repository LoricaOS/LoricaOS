#!/usr/bin/env python3
"""Run LoricaOS account writers against temporary files with injected I/O failures."""
import os
from pathlib import Path
import subprocess
import tempfile

if not __debug__:
    raise SystemExit("Tests require assertions. Remove -O and PYTHONOPTIMIZE.")

ROOT = Path(__file__).resolve().parents[1]
DRIVER = r"""
#include <assert.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "libinstall.h"
#include "password_input.h"

static const char *fault, *target, *active;
static int first;
static int fail(const char *op) {
    if (strcmp(fault, op) || (*target && (!active || strcmp(target, active)))) return 0;
    errno = EIO;
    return 1;
}
static const char *local(const char *path) {
    assert(!strncmp(path, "/etc/", 5) || !strncmp(path, "/home", 5));
    assert(!strstr(path, ".."));
    return path + 1;
}
static int mock_open(const char *path, int flags, ...) {
    active = strrchr(path, '/') + 1;
    first = 1;
    if (fail("open")) return -1;
    return open(local(path), flags, 0600);
}
static ssize_t mock_write(int fd, const void *buf, size_t len) {
    if (fail("write")) return -1;
    if (fail("zero")) return 0;
    if (fail("interrupted") && first) { first = 0; errno = EINTR; return -1; }
    if (fail("partial") && !first) return -1;
    first = 0;
    if ((fail("short") || fail("partial")) && len > 3) len = 3;
    return write(fd, buf, len);
}
static int mock_close(int fd) {
    int rc = close(fd);
    return fail("close") ? -1 : rc;
}
static int mock_fclose(FILE *fp) {
    int rc = fclose(fp);
    return fail("fclose") ? EOF : rc;
}
int install_admin_enter(const char *prog, int *argc, char ***argv, const char *pw) {
    (void)argc; (void)argv; (void)pw;
    assert(!strcmp(prog, "/bin/useradd") || !strcmp(prog, "/bin/adminpw"));
    return fail("auth") ? -1 : 0;
}
static int mock_hash(const char *pw, char *out, int size) {
    assert(!strcmp(pw, "fixture") && size > 8);
    strcpy(out, "new-hash");
    return 0;
}
#define open mock_open
#define write mock_write
#define close mock_close
#define fopen(path, mode) fopen(local(path), mode)
#define fclose mock_fclose
#define ferror(fp) (fail("read") || ferror(fp))
#define access(path, mode) access(local(path), mode)
#define chmod(path, mode) (fail("chmod") ? -1 : chmod(local(path), mode))
#define mkdir(path, mode) (fail("home") ? -1 : mkdir(local(path), mode))
#define lstat(path, st) lstat(local(path), st)
#define chown(path, uid, gid) ((void)local(path), (uid) == (gid) ? 0 : -1)
#define fsync(fd) (fail("fsync") ? -1 : fsync(fd))
#define sync() ((void)0)
#define crypt(pw, salt) ((char *)0)
#include "user/lib/libinstall/credentials.c"
#define install_hash_password mock_hash
#define main useradd_main
#include "user/bin/useradd/main.c"
#undef main
#define main adminpw_main
#include "user/bin/adminpw/main.c"
#undef main

int main(int argc, char **argv) {
    fault = argv[1]; target = argv[2];
    if (!strcmp(argv[3], "useradd")) return useradd_main(argc - 3, argv + 3);
    if (!strcmp(argv[3], "adminpw")) return adminpw_main(argc - 3, argv + 3);
    return install_write_credentials("alice", argv[4], argv[5]) != 0;
}
"""

files = {
    "passwd": "live:x:0:0:Live:/home/live:/bin/stsh\n",
    "shadow": "live:old-hash:19814:0:99999:7:::\n",
    "group": "live:x:0:live\nwheel:x:999:live\n",
    "aegis/admin": "old-hash\n",
}

with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    binary = tmp / "account-writes"
    (tmp / "crypt.h").write_text("")  # No host crypt calls.
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-Wall", "-Wextra", "-Werror",
                    "-I", tmp, "-I", ROOT, "-I", ROOT / "user/lib/libinstall",
                    "-x", "c", "-", "-o", binary],
                   cwd=ROOT, input=DRIVER.encode(), check=True)

    def run(tool, *args, error="", target="", ok=False, changes=None, unchanged=False):
        with tempfile.TemporaryDirectory(dir=tmp) as root:
            etc = Path(root, "etc")
            (etc / "aegis").mkdir(parents=True)
            before = {**files, **(changes or {})}
            for name, contents in before.items():
                (etc / name).write_text(contents)
            p = subprocess.run([binary, error, target, tool, *args], cwd=root,
                               input="fixture\nfixture\n", text=True, capture_output=True, timeout=3)
            detail = (tool, args, error, target, p.returncode, p.stdout, p.stderr)
            assert p.returncode == (0 if ok else 1), detail
            if tool != "primary":
                assert ("created '" in p.stdout or "password changed." in p.stdout) == ok, detail
            after = {name: (etc / name).read_text() for name in files}
            if unchanged:
                assert before == after, detail
            if ok and tool != "useradd":
                assert (etc / "aegis/admin").stat().st_mode & 0o777 == 0o600
            if ok and tool == "useradd":
                assert Path(root, "home/alice/Pictures").is_dir() == ("-M" not in args)
            return after

    for error in ("close", "fsync", "open", "write", "zero", "partial"):
        for target in ("passwd", "group", "shadow"):
            after = run("useradd", "alice", error=error, target=target)
            if target != "passwd":
                assert after["passwd"] == files["passwd"]
        run("adminpw", error=error)
        run("primary", "new-hash", "admin-hash", error=error, target="admin")
    for error in ("", "short", "interrupted"):
        assert run("useradd", "alice", error=error, ok=True) == {
            **files,
            "passwd": files["passwd"] + "alice:x:1000:1000:alice:/home/alice:/bin/stsh\n",
            "group": files["group"] + "alice:x:1000:\n",
            "shadow": files["shadow"] + "alice:new-hash:19814:0:99999:7:::\n",
        }
        assert run("adminpw", error=error, ok=True) == {**files, "aegis/admin": "new-hash\n"}
        assert run("primary", "new-hash", "admin-hash", error=error, ok=True) == {
            "passwd": "alice:x:0:0:alice:/home/alice:/bin/stsh\n",
            "group": "alice:x:0:alice\nwheel:x:999:alice\n",
            "shadow": "alice:new-hash:19814:0:99999:7:::\n",
            "aegis/admin": "admin-hash\n",
        }
    for error in ("read", "fclose", "auth"):
        run("useradd", "alice", error=error, unchanged=True)
    for error in ("auth", "chmod"):
        run("adminpw", error=error, unchanged=True)
    run("useradd", "alice", error="home")
    run("useradd", "live", unchanged=True)
    for shell in ("relative", "/bin/sh:extra", "/bin/sh\n", "/" + "x" * 600):
        run("useradd", "-s", shell, "alice", unchanged=True)
    for name, extra in (("passwd", "partial"), ("passwd", "existing:x:65535:0::/:/bin/sh\n"),
                        ("passwd", "existing:x:invalid:0::/:/bin/sh\n"),
                        ("group", "alice:x:1600:\n"), ("shadow", "alice:previous:\n")):
        run("useradd", "alice", changes={name: files[name] + extra}, unchanged=True)
    after = run("useradd", "-M", "-s", "/bin/sh", "alice", ok=True,
                changes={"group": files["group"] + "other:x:1200:\n"})
    assert after["passwd"].endswith("alice:x:1201:1201:alice:/home/alice:/bin/sh\n")
    run("primary", "x" * 600, "admin-hash", unchanged=True)
    run("primary", "new-hash", "x" * 254, unchanged=True)
    print("account writes: PASS")
