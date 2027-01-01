#!/usr/bin/env python3
"""Prepare private live roots for `make session-probe-media`.

Input component directories must already have the matching local Glyph SDK.
Build the normal executable first and compare it with the ISO, then relink
with the test wrapper. Never modify a source tree, a package or a disk.
"""
import argparse
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile

from catalog_guest import file_bytes
from install_media import read_modules


TOOLS = Path(__file__).resolve().parent
OUT = TOOLS.parent / "build/session-probes/work"
expand = runpy.run_path(str(TOOLS / "build-install-media.py"))["expand"]


def run(*command, **kwargs):
    subprocess.run(command, check=True, **kwargs)


def compile_pair(work, name, source, power=False):
    """Use each component's actual sources, flags and link order, offline."""
    target = "lumen.elf" if name == "lumen" else "component.elf"
    for path in ("VERSION", "GLYPH_VERSION", "Makefile"):
        shutil.copyfile(source / path, work / path)
    for path in ("src", "toolkit"):
        shutil.copytree(source / path, work / path)
    if (work / "toolkit/VERSION").read_bytes() != (work / "GLYPH_VERSION").read_bytes():
        raise RuntimeError(f"{name}: wrong local SDK")
    make = [os.environ.get("PROBE_MAKE", "make"), "-s", "-B", "-o", "toolkit/.ready", target]
    run(*make, cwd=work)
    strip = os.environ.get("STRIP", "strip")
    run(strip, "-o", "normal", target, cwd=work)
    if (work / "normal").read_bytes() != file_bytes(OUT / "base.img", "bin/" + name):
        raise RuntimeError(f"{name}: uninstrumented build does not match the desktop ISO")
    if power:
        wrapper = "session-power-probe.c"
        flags = "-Wl,--wrap=kill"
    elif name == "lumen":
        wrapper = "session-loss-probe.c"
        flags = "-DLOSS_MATRIX -Wl,--wrap=write -Wl,--wrap=read"
    else:
        wrapper = "session-panel-probe.c"
        flags = "-Wl,--wrap=lumen_connect"
    shutil.copyfile(TOOLS / wrapper, work / wrapper)
    with (work / "Makefile").open("a") as out:
        out.write(f"\nSRCS += {wrapper}\nCFLAGS += {flags}\n")
    run(*make, cwd=work)
    run(strip, "-o", name, target, cwd=work)


def replace(work, image, name):
    for command in (f"rm /bin/{name}", f"write {name} /bin/{name}",
                    f"set_inode_field /bin/{name} mode 0100755"):
        run("debugfs", "-w", "-R", command, image, cwd=work)
    # debugfs can exit zero after reporting a failed operation.
    if file_bytes(image, "bin/" + name) != (work / name).read_bytes():
        raise RuntimeError(f"{name}: image readback failed")


def finish(image):
    run("e2fsck", "-fn", image)
    size = len(image.read_bytes().rstrip(b"\0"))
    os.truncate(image, (size + 4095) // 4096 * 4096)


def action_probe(source):
    """Add only a test bundle. In particular, don't wrap Lumen or kill()."""
    image = OUT / "actions.img"
    expand(OUT / "base.img", image)
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        sdk = source.resolve() / "toolkit"
        run(os.environ.get("MUSL_CC", "musl-gcc"), "-O2", "-s", "-fno-pie", "-no-pie",
            "-Wall", "-Wextra", "-Werror", "-I", sdk / "include", "-o", "actionprobe",
            TOOLS / "session-action-probe.c", "-L", sdk / "lib", "-lglyph", cwd=work)
        (work / "app.ini").write_text("name=Action Probe\nexec=actionprobe\n")
        (work / "policy").write_text("service\n")
        run("debugfs", "-w", "-R", "mkdir /apps/actionprobe", image)
        for name, path in (("actionprobe", "apps/actionprobe/actionprobe"),
                           ("app.ini", "apps/actionprobe/app.ini"),
                           ("policy", "etc/aegis/caps.d/actionprobe")):
            run("debugfs", "-w", "-R", f"write {name} /{path}", image, cwd=work)
            if file_bytes(image, path) != (work / name).read_bytes():
                raise RuntimeError("failed to stage " + path)
        run("debugfs", "-w", "-R", "set_inode_field /apps/actionprobe/actionprobe mode 0100755", image)
    finish(image)


def build(name, source, power=False):
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        image = OUT / ("power.img" if power else name + ".img")
        expand(OUT / "base.img", image)
        compile_pair(work, name, source, power)
        replace(work, image, name)
        if name == "lumen" and not power:
            cc = os.environ.get("STATIC_CC", "musl-gcc")
            for traced in (False, True):
                flags = ["-DVIGIL_TRACE_UNMANAGED_WAITS"] if traced else []
                run(cc, "-static", "-O2", "-Wall", "-Wextra", *flags, "-o", "init",
                    TOOLS.parent / "user/bin/vigil/main.c", cwd=work)
                run(os.environ.get("STRIP", "strip"), "-o", "vigil", "init", cwd=work)
                if not traced and (work / "vigil").read_bytes() != file_bytes(image, "bin/vigil"):
                    raise RuntimeError("Vigil does not match the desktop ISO")
            replace(work, image, "vigil")
        finish(image)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("iso", type=Path)
    cli.add_argument("lumen")
    cli.add_argument("shell")
    cli.add_argument("dock")
    args = cli.parse_args()
    sources = {"lumen": args.lumen, "lumen-shell": args.shell, "citadel-dock": args.dock}
    if args.iso.resolve().is_relative_to(OUT.parent.resolve()):
        cli.error("the source ISO must be outside the disposable output directory")
    # Fail closed on an interrupted rebuild. Make publishes a new manifest
    # only after staging and moving the source copy and all probes.
    (OUT.parent / "SHA256SUMS").unlink(missing_ok=True)
    if not args.iso.is_file() or not all(sources.values()):
        cli.error("set LIFECYCLE_DESKTOP, LUMEN_SRC, SHELL_SRC and DOCK_SRC")
    OUT.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(args.iso, OUT / "desktop.iso")
    with tempfile.TemporaryDirectory() as tmp:
        paths = {"rootfs.img": "base.img", "esp.img": "module",
                 "aegis.elf": "aegis.elf", "iwlwifi.ucode": "iwlwifi.ucode"}
        command = ["xorriso", "-osirrox", "on", "-indev", OUT / "desktop.iso"]
        for name, dest in paths.items():
            command.extend(["-extract", "/boot/" + name, dest])
        run(*command, cwd=tmp)
        # Use only the raw ESP, not the installation template, on the probes.
        root, esp, _ = read_modules(Path(tmp) / "base.img", Path(tmp) / "module")
        (OUT / "base.img").write_bytes(root)
        (OUT / "esp.img").write_bytes(esp)
        for dest in ("aegis.elf", "iwlwifi.ucode"):
            (OUT / dest).write_bytes((Path(tmp) / dest).read_bytes())
    if (file_bytes(OUT / "base.img", "etc/aegis/autologin") != b"live\n"
            or file_bytes(OUT / "base.img", "etc/aegis/update/aegis.elf") != (OUT / "aegis.elf").read_bytes()):
        raise RuntimeError("expected live autologin with a matching update kernel")
    for name, source in sources.items():
        build(name, Path(source))
    build("lumen", Path(args.lumen), power=True)
    action_probe(Path(args.lumen))


if __name__ == "__main__":
    main()
