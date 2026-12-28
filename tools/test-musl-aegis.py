#!/usr/bin/env python3
"""Validate exact patches and run the patched posix_spawn in a host model.

Usage: python3 -B tools/test-musl-aegis.py references/musl-1.2.5.tar.gz
No downloads and no Linux toolchain required. The source archive must match the
builder's pinned SHA256. This does not replace an Aegis VM regression run.
"""
import hashlib
import os
from pathlib import Path
import runpy
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile

if not __debug__:
    raise SystemExit("Tests require assertions. Remove -O and PYTHONOPTIMIZE.")

TOOLS = Path(__file__).resolve().parent
PATCH = runpy.run_path(str(TOOLS / "patch-musl-aegis.py"))


def check_builder(root, archive, arm):
    """Exercise both shell recipes with the host toolchains stubbed out."""
    builder = "build-arm64-userland.sh" if arm else "build-musl.sh"
    workspace = root / builder
    install = workspace / "build" / ("musl-arm64" if arm else "musl-dynamic")
    sources = workspace / "build" / ("musl-arm64-obj" if arm else "musl-aegis-source")
    for directory in ("tools", "references/musl-1.2.5", "mockbin"):
        (workspace / directory).mkdir(parents=True)
    for name in (builder, "patch-musl-aegis.py"):
        shutil.copyfile(TOOLS / name, workspace / "tools" / name)
    tarball = workspace / "references/musl-1.2.5.tar.gz"
    shutil.copyfile(archive, tarball)
    stale = workspace / "references/musl-1.2.5/configure"
    stale.write_text("untrusted extracted tree\n")
    # Even a complete legacy installation must be rebuilt without a stamp.
    libc = install / "usr/lib" / ("libc.a" if arm else "libc.so")
    libc.parent.mkdir(parents=True)
    libc.write_text("legacy libc\n")
    if arm:
        for name in ("usr/include/stdio.h", "usr/lib/crt1.o", "usr/lib/crti.o",
                     "usr/lib/crtn.o", "bin/aarch64-musl-gcc"):
            path = install / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch(mode=0o755)
    scripts = {
        "file": '#!/bin/sh\necho "$1: ELF $ARCH"\n',
        "nproc": '#!/bin/sh\necho 2\n',
        "curl": '#!/bin/sh\necho "bad download"\n',
        "tar": f"""#!/bin/sh
set -e
{shlex.quote(shutil.which("tar"))} "$@"
echo '#!/bin/sh' > "$4/musl-1.2.5/configure"
""",
        "make": """#!/bin/sh
set -eu
if [ "$1" = install ]; then
    dest="${2#DESTDIR=}"
    mkdir -p "$dest/usr/lib" "$dest/usr/bin" "$dest/usr/include"
    if [ "$ARCH" = aarch64 ]; then
        echo rebuilt > "$dest/usr/lib/libc.a"
        touch "$dest/usr/include/stdio.h"
        for obj in crt1 crti crtn; do touch "$dest/usr/lib/$obj.o"; done
    else
        echo rebuilt > "$dest/usr/lib/libc.so"
        # Pre-fixed specs avoid GNU sed requirements in this Darwin host test.
        echo "$dest/usr/lib $dest/usr/include" > "$dest/usr/lib/musl-gcc.specs"
    fi
fi
""",
    }
    for tool in ("gcc", "ar", "ranlib", "strip"):
        scripts["test-" + tool] = "#!/bin/sh\nexit 0\n"
    if arm:
        headers = workspace / "compiler headers"
        headers.mkdir()
        (headers / "stdatomic.h").write_text("#define COMPILER_ATOMICS 1\n")
        scripts["test-gcc"] = f"""#!/bin/sh
case "$1" in
    -print-file-name=include) echo {shlex.quote(str(headers))} ;;
    -nostdinc) case " $* " in *" -E "*) exec cc "$@" ;; esac ;;
esac
"""
    for name, contents in scripts.items():
        path = workspace / "mockbin" / name
        path.write_text(contents)
        path.chmod(0o755)
    env = dict(os.environ, PATH=str(workspace / "mockbin") + ":" + os.environ["PATH"],
               ARCH="aarch64" if arm else "x86-64", ARM64_CROSS="test-")

    def build(success=True):
        result = subprocess.run(["bash", "tools/" + builder], cwd=workspace,
                                env=env, text=True, capture_output=True, timeout=30)
        if (result.returncode == 0) != success:
            raise AssertionError(result.stdout + result.stderr)
        return result.stdout + result.stderr

    if arm:
        subprocess.run(["bash", "tools/" + builder, "--sysroot-only"], cwd=workspace,
                       env=env, check=True, capture_output=True, timeout=30)
        assert not (workspace / "build/blobs-arm64").exists()
        subprocess.run([install / "bin/aarch64-musl-gcc", "-E", "-x", "c", "-"],
                       input="#include <stdatomic.h>\n#ifndef COMPILER_ATOMICS\n#error missing compiler headers\n#endif\n",
                       cwd=workspace, env=env, text=True, check=True, stdout=subprocess.DEVNULL)
    else:
        assert "skipping" not in build()
    assert libc.read_text() == "rebuilt\n"
    assert "skipping" in build()
    if not arm:
        runtime = workspace / "libssp-compiler.a"
        runtime.write_bytes(b"compiler runtime")
        compiler = workspace / "mockbin/with-ssp"
        compiler.write_text('#!/bin/sh\nset -eu\ntest "$1" = -print-file-name=libssp_nonshared.a\n'
                            f'echo {shlex.quote(str(runtime))}\n')
        compiler.chmod(0o755)
        env["REALGCC"] = str(compiler)
        assert "skipping" not in build()
        assert (install / "usr/lib/libssp_nonshared.a").read_bytes() == runtime.read_bytes()
        for name in ("usr/bin/musl-gcc", "usr/lib/musl-gcc.specs"):
            missing = install / name
            missing.unlink()
            assert "skipping" not in build()
            assert missing.stat().st_size > 0
            assert "skipping" in build()
    if arm:
        env["ARM64_CROSS"] = str(workspace / "mockbin/test-")
        assert "skipping" not in build()
        assert "skipping" in build()
    source = sources / "musl-1.2.5"
    (source / "src/process/posix_spawn.c").write_text("stale source\n")
    helper = workspace / "tools/patch-musl-aegis.py"
    helper.write_text(helper.read_text() + "\n# simulated patch revision\n")
    assert "skipping" not in build()
    for name, *_ in PATCH["FILES"]:
        assert (source / name).read_bytes() == (root / name).read_bytes()
    assert stale.read_text() == "untrusted extracted tree\n"
    assert "skipping" in build()
    # Failed verification must preserve the last good installation and stamp.
    stamp = install / ".aegis-recipe"
    previous = stamp.read_bytes()
    helper.write_text(helper.read_text() + "\n# another revision\n")
    tarball.write_bytes(b"not a musl release")
    assert "SHA256 mismatch" in build(success=False)
    tarball.unlink()
    assert "SHA256 mismatch" in build(success=False)
    assert not tarball.exists()
    assert libc.read_text() == "rebuilt\n" and stamp.read_bytes() == previous
    print(f"{builder}: legacy cache/patch invalidation/fresh source/checksum PASS")


def main(archive):
    if hashlib.sha256(archive.read_bytes()).hexdigest() != PATCH["TARBALL_SHA256"]:
        raise ValueError("not the pinned musl 1.2.5 tarball")
    with tempfile.TemporaryDirectory(prefix="musl-aegis-test-") as directory:
        root = Path(directory)
        with tarfile.open(archive) as tar:
            for name, _, _, _ in PATCH["FILES"]:
                dest = root / name
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(tar.extractfile("musl-1.2.5/" + name).read())
            spawn_header = tar.extractfile("musl-1.2.5/include/spawn.h").read().decode()
            fdop = tar.extractfile("musl-1.2.5/src/process/fdop.h").read()

        pristine = {name: (root / name).read_bytes() for name, *_ in PATCH["FILES"]}
        PATCH["patch_tree"](root)
        patched = {name: (root / name).read_bytes() for name in pristine}
        PATCH["patch_tree"](root)
        assert patched == {name: (root / name).read_bytes() for name in pristine}
        # A mismatch must reject the entire patch, not partially patch spawn.
        for name, data in pristine.items():
            (root / name).write_bytes(data)
        resolver = root / "src/network/res_msend.c"
        resolver.write_bytes(resolver.read_bytes() + b"\n/* unexpected edit */\n")
        try:
            PATCH["patch_tree"](root)
        except ValueError:
            pass
        else:
            raise AssertionError("unexpected upstream source was accepted")
        assert (root / "src/process/posix_spawn.c").read_bytes() == pristine[
            "src/process/posix_spawn.c"]
        for name, data in patched.items():
            (root / name).write_bytes(data)

        # Use musl's actual spawn ABI, substituting host basic type definitions.
        start = spawn_header.index("#include <features.h>")
        end = spawn_header.index("#include <bits/alltypes.h>") + len(
            "#include <bits/alltypes.h>")
        spawn_header = (spawn_header[:start] +
                        "#include <signal.h>\n#include <sys/types.h>" +
                        spawn_header[end:])
        (root / "spawn.h").write_text(spawn_header)
        (root / "fdop.h").write_bytes(fdop)
        (root / "syscall.h").write_text("""
#define SYS_dup2 1
#define SYS_close 2
#define SYS_fcntl 3
#define SYS_setsid 4
#define SYS_setpgid 5
#define SYS_setgid 6
#define SYS_setuid 7
#define SYS_getgid 8
#define SYS_getuid 9
#define SYS_chdir 10
#define SYS_fchdir 11
#define __syscall test_syscall
#define __sys_open test_open
""")
        (root / "lock.h").write_text("""
static volatile int __abort_lock[1];
#define LOCK(x) test_lock(x)
#define UNLOCK(x) test_unlock(x)
""")
        (root / "pthread_impl.h").write_text("""
#include <limits.h>
#ifndef _NSIG
#define _NSIG NSIG
#endif
#ifndef CLONE_VM
#define CLONE_VM 0x100
#define CLONE_VFORK 0x4000
#endif
static sigset_t test_all_signals;
#define SIGALL_SET (&test_all_signals)
#define __clone test_clone
#define __get_handler_set test_handlers
#define __libc_sigaction test_sigaction
""")
        (root / "posix_spawn.c").write_bytes(patched["src/process/posix_spawn.c"])
        executable = root / "test"
        cmd = shlex.split(os.environ.get("CC", "cc"))
        # Upstream deliberately uses i-32<3U to test musl's internal signals.
        cmd += ["-O2", "-Wall", "-Wextra", "-Werror", "-Wno-sign-compare",
                "-I" + str(root),
                str(TOOLS / "musl-spawn-test.c"), "-o", str(executable)]
        subprocess.run(cmd, check=True)
        subprocess.run([str(executable)], check=True, timeout=10)
        check_builder(root, archive, arm=False)
        check_builder(root, archive, arm=True)
        print(f"{PATCH['VERSION']}: exact-source/idempotence/rejection PASS")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(Path(sys.argv[1]))
