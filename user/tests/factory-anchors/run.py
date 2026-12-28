#!/usr/bin/env python3
"""Exercise both production rootfs builders. Add --real for e2fsprogs checks."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

if not __debug__:
    raise SystemExit("Tests require assertions. Remove -O and PYTHONOPTIMIZE.")

ROOT = Path(__file__).resolve().parents[3]
ANCHORS = ("/bin", "/sbin", "/apps")
SERVER = "build/rootfs-server.img"
DESKTOP = "build/rootfs-desktop.img"
OVERLAY = "build/desktop-overlay"
DB = "build/desktop-overlay.db"
GUI = "user/bin/gui-installer/gui-installer.elf"
GUI_INI = "rootfs-desktop/apps/gui-installer/app.ini"
GUI_CAPS = "rootfs-desktop/etc/aegis/caps.d/gui-installer"
parser = argparse.ArgumentParser()
parser.add_argument("--real", action="store_true")
args = parser.parse_args()

# Store the simulated layout in the image itself so the real copy, resize
# and publish steps exercise the same server -> desktop handoff.
MOCK = r'''#!/usr/bin/env python3
import json, os, pathlib, shlex, sys
tool=pathlib.Path(sys.argv[0]).name
if tool in ("resize2fs","e2fsck"):
    sys.exit(0)
a=sys.argv[1:]
image=pathlib.Path(a[-1])
if tool=="mke2fs":
    layout={"/":"directory"}
else:
    with image.open("rb") as stream:
        layout=json.loads(stream.readline())
    if "-R" in a:
        path=shlex.split(a[a.index("-R")+1])[1]
        if path in layout: print("Inode: 12   Type: "+layout[path]+"    Mode: 0755")
        else: print("File not found by ext2_lookup", file=sys.stderr)
        sys.exit(0)
    for line in pathlib.Path(a[a.index("-f")+1]).read_text().splitlines():
        p=shlex.split(line)
        if p[0]=="mkdir": layout[p[1]]="directory"
        elif p[0]=="rm": del layout[p[1]]
        elif p[0]=="write": layout[p[2]]="regular"
        elif p[0]=="symlink": layout[p[1]]="symlink"
    if "BAD_ANCHOR" in os.environ:
        kind=os.environ["BAD_ANCHOR"]
        if kind=="missing": del layout["/apps"]
        else: layout["/apps"]=kind
    if "WRITE_ERROR" in os.environ:
        print("write: Could not allocate block in ext2 filesystem", file=sys.stderr)
image.write_text(json.dumps(layout)+"\n")
'''


def fixture(base):
    (base / "tools").mkdir(parents=True)
    for script in ("build-rootfs.sh", "assemble-desktop-rootfs.sh",
                   "rootfs-common.sh", "stage-desktop-fonts.sh"):
        shutil.copy(ROOT / "tools" / script, base / "tools")
    (base / "assets").symlink_to(ROOT / "assets", target_is_directory=True)
    for path, contents in {
        "rootfs/lib/.keep": "",
        "rootfs/etc/aegis/admin": "credential",
        "rootfs/etc/aegis/caps.d/configure": "firstboot AUTH INSTALL\n",
        "rootfs/etc/aegis/caps.d/chronos": (ROOT / "rootfs/etc/aegis/caps.d/chronos").read_text(),
        "rootfs/etc/lorica-version": "__LORICA_VERSION__\n",
        "payload": "fixture payload\n",
        "rootfs.manifest": (
            "payload /lib/ld-musl-x86_64.so.1\n"
            "payload /bin/probe\npayload /sbin/probe\n"
            "build/herald-sample.hpkg /usr/share/herald/sample.hpkg\n"
            "build/herald-sample.hpkg.sig /usr/share/herald/sample.hpkg.sig\n"
            "build/lorica-release.db /etc/aegis/herald/db\n"),
        "build/lorica-release.db": "loricaos-release\t1\t\tbuilt-in\n",
        DB: "lumen\t1\t\tprobe\nloricaos-release\t1\t\tbuilt-in\ndesktop\t1\t\tbuilt-in\n",
        OVERLAY + "/bin/lumen": "compositor",
        OVERLAY + "/bin/bastion": "greeter",
        OVERLAY + "/usr/share/fonts/Inter-Regular.ttf": "original package font",
        GUI: "installer",
        GUI_INI: "exec=gui-installer\n",
        GUI_CAPS: "installer policy",
    }.items():
        file = base / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(contents)


def build(base, image, *, direct=False, real=False, error=None, **extra):
    env = dict(os.environ, LORICA_VERSION="1", AUTOLOGIN="live", STRIP_TOOL="false")
    env.pop("AEGIS_PROFILE", None)
    if not real:
        env.update(PATH=str(mock_bin) + os.pathsep + env["PATH"],
                   DEBUGFS="debugfs", MKE2FS="mke2fs")
    if image == SERVER:
        env["AEGIS_PROFILE"] = "server"
    env.update(extra)
    script = "build-rootfs.sh" if image == SERVER or direct else "assemble-desktop-rootfs.sh"
    result = subprocess.run(["bash", "tools/" + script, image], cwd=base, env=env,
                            text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if error:
        assert result.returncode != 0 and error in result.stdout, result.stdout
    else:
        assert result.returncode == 0, result.stdout


def layout(image):
    with image.open("rb") as stream:
        return json.loads(stream.readline())


def check_real(base):
    for tool in ("debugfs", "mke2fs", "e2fsck", "resize2fs"):
        if not shutil.which(os.environ.get(tool.upper()) or tool):
            raise SystemExit("--real requires " + tool)
    debugfs = os.environ.get("DEBUGFS") or "debugfs"
    fixture(base)
    build(base, SERVER, real=True)
    build(base, DESKTOP, real=True)
    for image, mib in ((SERVER, 44), (DESKTOP, 48)):
        path = base / image
        # Match the kernel's zero-extension before inspecting the image.
        with path.open("r+b") as stream:
            stream.truncate(mib << 20)
        subprocess.run(["e2fsck", "-fn", str(path)], check=True, stdout=subprocess.DEVNULL)

        def inspect(command):
            return subprocess.check_output([debugfs, "-R", command, str(path)],
                                           stderr=subprocess.DEVNULL)

        for anchor in ANCHORS:
            assert b"Type: directory" in inspect("stat " + anchor)
        assert b"0600" in inspect("stat /etc/aegis/admin")
        assert inspect("cat /etc/aegis/configured") == b"1\n"
        assert b"configure" not in inspect("ls -p /etc/aegis/caps.d")
        assert inspect("cat /etc/aegis/caps.d/chronos").split() == [b"service", b"NET_SOCKET", b"TIME"]
        assert b"0755" in inspect("stat /bin/probe")
        assert inspect("cat /etc/lorica-version") == b"1\n"
        if image == SERVER:
            assert b"gui-installer" not in inspect("ls -p /apps")
            assert b"fonts" not in inspect("ls -p /usr/share")
            assert inspect("cat /etc/aegis/herald/db") == (base / "build/lorica-release.db").read_bytes()
            continue
        for source, dest in ((GUI, "/apps/gui-installer/gui-installer"),
                             (GUI_INI, "/apps/gui-installer/app.ini"),
                             (GUI_CAPS, "/etc/aegis/caps.d/gui-installer"),
                             (OVERLAY + "/bin/lumen", "/bin/lumen"),
                             (DB, "/etc/aegis/herald/db")):
            assert inspect("cat " + dest) == (base / source).read_bytes(), dest
        assert inspect("cat /etc/aegis/autologin") == b"live\n"
        for font, alias in (("LoricaSans", "Inter"), ("LoricaMono", "JetBrainsMono")):
            expected = (base / "assets" / (font + "-Regular.ttf")).read_bytes()
            for name in (font, alias):
                assert inspect("cat /usr/share/fonts/" + name + "-Regular.ttf") == expected
    fonts = base / OVERLAY / "usr/share/fonts"
    assert list(fonts.iterdir()) == [fonts / "Inter-Regular.ttf"]
    assert (fonts / "Inter-Regular.ttf").read_text() == "original package font"
    with (base / "rootfs.manifest").open("a") as manifest:
        manifest.write("payload /bin/probe\n")  # duplicate write, debugfs exits zero
    build(base, SERVER, real=True, error="failed to write")
    print("factory: real ext2 images clean, overlay, installer, fonts and write failure verified")


with tempfile.TemporaryDirectory(prefix="lorica-factory-anchors-") as directory:
    tmp = Path(directory)
    mock_bin = tmp / "mock"
    mock_bin.mkdir()
    for name in ("debugfs", "mke2fs", "e2fsck", "resize2fs"):
        tool = mock_bin / name
        tool.write_text(MOCK)
        tool.chmod(0o755)

    base = tmp / "profiles"
    fixture(base)
    build(base, DESKTOP, direct=True, error="make rootfs")
    assert not (base / DESKTOP).exists()
    build(base, SERVER)
    build(base, DESKTOP)
    server = layout(base / SERVER)
    desktop = layout(base / DESKTOP)
    for entries in (server, desktop):
        assert all(entries.get(a) == "directory" for a in ANCHORS), entries
    assert not any(p.startswith("/apps/") for p in server)
    assert desktop["/apps/gui-installer/gui-installer"] == "regular"
    for profile in ({}, {"AEGIS_PROFILE": "desktop"}):
        build(base, DESKTOP, direct=True, **profile)
        assert layout(base / DESKTOP) == desktop
    build(base, DESKTOP, direct=True, AEGIS_PROFILE="typo", error="unknown AEGIS_PROFILE")
    print("factory: both production builders and direct desktop dispatch verified")

    for tree in ("rootfs", "rootfs-desktop", OVERLAY):
        for anchor in ANCHORS:
            (base / (tree + anchor)).mkdir(exist_ok=True)
    build(base, SERVER)
    build(base, DESKTOP)
    print("factory: existing anchor directories accepted")

    cases = 0
    for image, tree in ((SERVER, "rootfs"), (DESKTOP, "rootfs-desktop"), (DESKTOP, OVERLAY)):
        for anchor in ANCHORS:
            for kind in ("file", "symlink", "dangling"):
                invalid = tmp / ("invalid-" + str(cases))
                fixture(invalid)
                entry = invalid / (tree + anchor)
                if entry.exists():
                    shutil.rmtree(entry)
                if kind == "file":
                    entry.write_text("not a directory")
                else:
                    entry.symlink_to("." if kind == "symlink" else "absent")
                build(invalid, image, error="granting anchor must be a real directory")
                assert not (invalid / image).exists()
                cases += 1
    print(f"factory: {cases} file/symlink/dangling conflicts rejected before assembly")

    for image in (SERVER, DESKTOP):
        original = (base / image).read_bytes()
        for kind in ("missing", "regular", "symlink"):
            build(base, image, BAD_ANCHOR=kind, error="missing/non-directory granting anchor")
        build(base, image, WRITE_ERROR="1", error="failed to write")
        assert (base / image).read_bytes() == original
    print("factory: both builders reject invalid final inodes and debugfs write errors")

    for path in (DB, GUI, GUI_INI, GUI_CAPS, OVERLAY + "/bin/lumen", "payload"):
        file = base / path
        contents = file.read_bytes()
        file.unlink()
        build(base, SERVER if path == "payload" else DESKTOP, error=path)
        file.write_bytes(contents)
    print("factory: missing required inputs rejected, keyless sample omitted")

    if args.real:
        check_real(tmp / "real")

print("factory anchor tests: PASS; guest INSTALL-denial check remains separate")
