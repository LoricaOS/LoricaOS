#!/usr/bin/env python3
"""Host tests. Aegis syscalls are mocked; no host identity changes are issued."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
CC = os.environ.get("CC", "cc")


def run(args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


with tempfile.TemporaryDirectory(prefix="lorica-auth-test-") as tmp:
    tmp = Path(tmp)
    # Darwin provides crypt in libc but no crypt.h; Linux provides libcrypt.
    (tmp / "crypt.h").write_text("char *crypt(const char *, const char *);\n")
    crypt_lib = [] if os.uname().sysname == "Darwin" else ["-lcrypt"]
    # The disk test replaces getrandom with a deterministic local stub.
    (tmp / "sys").mkdir()
    (tmp / "sys/random.h").write_text("")
    for name in ("auth", "home", "elevate", "login", "disk", "adminpw"):
        out = tmp / name
        run([CC, "-std=c11", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE",
             "-Wall", "-Wextra", "-I" + str(tmp),
             "-I" + str(ROOT / "user/lib/libinstall"),
             "-I" + str(ROOT / "user/lib/libauth"),
             str(HERE / (name + "_test.c")), "-o", str(out)] +
            (crypt_lib if name == "auth" else []))
        run([str(out)])

    # Compile the production dispatcher with side-effect-free operation mocks.
    # This isolates command policy from package/network/crypto implementation.
    main = (ROOT / "user/bin/herald/main.c").read_text().split(
        "int main(int argc, char **argv)\n", 1)[1]
    dispatcher = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int entered, recovered, operations, denied, recovery;
static int install_admin_enter(const char *p, int *n, char ***v, const char *pw)
{ (void)p;(void)n;(void)v;(void)pw; ++entered; return denied ? -1 : 0; }
static int txn_recover(void) { assert(entered); ++recovered; return recovery; }
static int txn_finalize(void) { assert(entered); ++operations; return 0; }
static int txn_rollback(void) { assert(entered); ++operations; return 0; }
static long syscall(long n) { (void)n; assert(entered); return 0; }
#define SYS_INSTALL_COMMIT 516
static void usage(void) {}
static int cmd_list(void) { ++operations; return 0; }
static int cmd_sync(void) { assert(entered); ++operations; return 0; }
static int cmd_upgrade(const char *s) { (void)s;assert(entered);++operations;return 0; }
static int cmd_verify(const char *s) { (void)s; ++operations; return 0; }
static int cmd_info(const char *s) { (void)s; ++operations; return 0; }
static int cmd_search(const char *s) { (void)s; ++operations; return 0; }
static int cmd_install(const char *s) { (void)s;assert(entered);++operations;return 0; }
static int cmd_install_named(const char *s) { return cmd_install(s); }
static int cmd_remove(const char *s) { return cmd_install(s); }
static int ends_with(const char *s, const char *end)
{ size_t n=strlen(s), m=strlen(end);return n>=m && !strcmp(s+n-m,end); }
int herald_main(int argc, char **argv)
''' + main + r'''
static void check(const char *command, const char *arg, int mutate)
{
    char *av[]={"herald",(char *)command,(char *)arg,NULL};
    for(int fail=0;fail<2;fail++) {
        entered=recovered=operations=0;denied=fail;recovery=mutate?0:1;
        int rc=herald_main(arg?3:2,av);
        assert(entered==mutate);
        if(mutate && fail) assert(rc==1 && !recovered && !operations);
        else assert(rc==0 && operations==1 && recovered==mutate);
    }
}
int main(void)
{
    check("list",NULL,0);check("search","foo",0);
    check("info","foo",0);check("verify","foo.hpkg",0);
    check("sync",NULL,1);check("upgrade",NULL,1);
    check("upgrade","foo",1);check("install","foo",1);
    check("install","foo.hpkg",1);check("remove","foo",1);
    const char *actions[]={"complete","rollback"};
    for(int i=0;i<2;i++) for(int fail=0;fail<2;fail++) {
        char *av[]={"herald","recover",(char *)actions[i],NULL};
        entered=recovered=operations=0;denied=fail;recovery=1;
        assert(herald_main(3,av)==fail);
        assert(entered==1 && recovered==!fail && operations==!fail);
    }
    char *invalid[]={"herald","recover","nonsense",NULL};
    entered=recovered=operations=0;denied=0;
    assert(herald_main(3,invalid)==2 && !entered && !recovered && !operations);
    puts("herald: all mutating commands/recovery authorize first; read-only never prompt or recover");
}
'''
    source = tmp / "herald_dispatch.c"
    source.write_text(dispatcher)
    out = tmp / "herald"
    run([CC, "-std=c11", "-Wall", "-Wextra", str(source), "-o", str(out)])
    run([str(out)])

    gui = (ROOT / "user/bin/gui-installer/main.c").read_text()
    targets = (ROOT / "user/lib/libinstall/admin_targets.h").read_text()
    assembly = (ROOT / "tools/assemble-desktop-rootfs.sh").read_text()
    fixed_gui_path = re.search(
        r'#define ADMIN_GUI_INSTALLER_TARGET "([^"]+)"', targets).group(1)
    deployed_gui_path = re.search(
        r'write_file "\$tmpelf" "([^"]+)" 0100755', assembly).group(1)
    assert fixed_gui_path == deployed_gui_path
    assert '"/bin/gui-installer"' not in gui
    print("GUI deployment: compiled target equals the exact assembled executable path")

    # Compile the actual wizard, not source slices that depend on comments.
    glyph = ROOT / "user/lib/glyph"
    out = tmp / "gui_navigation"
    run([CC, "-std=c11", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE",
         "-Wall", "-Wextra", "-I" + str(ROOT / "user/lib/libinstall"),
         "-I" + str(glyph), str(HERE / "gui_test.c"),
         str(ROOT / "user/bin/gui-installer/scene.c"),
         *(str(glyph / src) for src in ("draw.c", "font.c", "theme.c", "controls.c", "layout.c",
                                        "brand.c", "image_load.c")),
         "-lm", "-o", str(out)])
    run([str(out)])

    # Use the shipped MP3 and decoder, replacing only the device and clock.
    out = tmp / "installer_music"
    run([CC, "-O1", "-Wall", "-Wextra", "-pthread", "-I" + str(glyph),
         "-I" + str(glyph / "audio"), str(ROOT / "tools/installer-music-test.c"),
         str(glyph / "audio/audio.c"), "-o", str(out)])
    run([str(out)], cwd=ROOT)

    # Build the real lightweight archive rule in isolation. No disk/crypto
    # installer objects may be compiled or included by this target.
    run(["make", "-f", str(ROOT / "user/lib/libinstall/Makefile"),
         "libelevate.a", "CC=" + CC,
         "CFLAGS=-O2 -Wall -Wextra -Wno-deprecated-declarations",
         "VPATH=" + str(ROOT / "user/lib/libinstall")], cwd=tmp)
    members = subprocess.check_output(["ar", "-t", str(tmp / "libelevate.a")],
                                     text=True).splitlines()
    assert [m for m in members if m.endswith(".o")] == ["install_elevate.o"], members
    print("archive: real libelevate.a rule contains only install_elevate.o")

    (tmp / "trusted_key.h").write_text(
        "static const unsigned char herald_trusted_key[65] = {0x04};\n")
    for relative in ("user/lib/libauth/auth.c",
                     "user/lib/libinstall/credentials.c",
                     "user/bin/login/main.c", "user/bin/installer/main.c",
                     "user/bin/gui-installer/main.c", "user/bin/useradd/main.c",
                     "user/bin/adminpw/main.c", "user/bin/herald/main.c",
                     "user/bin/lorica-update/main.c"):
        run([CC, "-std=c11", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE",
             "-Wall", "-Wextra", "-Wno-deprecated-declarations",
             "-fsyntax-only", "-I" + str(tmp),
             "-I" + str(ROOT / "user/lib/libauth"),
             "-I" + str(ROOT / "user/lib/libinstall"),
             "-I" + str(ROOT / "user/lib/glyph"), str(ROOT / relative)])
    print("syntax: all nine changed production translation units")
print("auth migration host tests: PASS (mocked Aegis boundary, not an ISO boot)")
