#!/usr/bin/env python3
"""Stage the x86-64 WPE development sysroot and separate LoricaOS test overlay."""
import argparse
import concurrent.futures
import hashlib
import os
from pathlib import Path
import re
import shutil
import ssl
import subprocess
import tempfile
import xml.etree.ElementTree as ET

HERE = Path(__file__).resolve().parent
MULTIARCH = Path("usr/lib/x86_64-linux-gnu")
PRIVATE = Path("lib/lantern")
LOADER = "ld-linux-x86-64.so.2"
TLS_MODULE = "gio/modules/libgiognutls.so"
DNS_MODULE = PRIVATE / "libnss_lorica.so.2"
NSS_CONFIG = Path("etc/nsswitch.conf")
CA_FILE = "/etc/ssl/certs/ca-certificates.crt"
READELF = os.environ.get("READELF") or shutil.which("x86_64-elf-readelf") or "readelf"
# WebKit and GLib open these by name. DT_NEEDED alone does not find them.
HELPERS = (
    "wpe-webkit-2.0/WPEWebProcess",
    "wpe-webkit-2.0/WPEGPUProcess",
    "wpe-webkit-2.0/WPENetworkProcess",
    "wpe-webkit-2.0/injected-bundle/libWPEInjectedBundle.so",
    TLS_MODULE,
    "gstreamer-1.0/libgstcoreelements.so",
    "gstreamer1.0/gstreamer-1.0/gst-plugin-scanner",
)
EGL_VENDOR = Path("usr/share/glvnd/egl_vendor.d/50_mesa.json")
DRI = MULTIARCH / "dri/swrast_dri.so"
EGL_MODULES = ("libEGL_mesa.so.0", "libGLESv2.so.2")
CONTROL = [Path("usr/bin") / p for p in ("bwrap", "busybox", "xdg-dbus-proxy")]


def verify(path, sha):
    with path.open("rb") as f:
        actual = hashlib.file_digest(f, "sha256").hexdigest()
    if actual != sha:
        raise ValueError(f"SHA256 mismatch for {path.name}: got {actual}, expected {sha}")


def package(line, cache, offline):
    sha, name = line.split()
    path = cache / Path(name).name
    if path.exists() or offline:
        verify(path, sha)
        return path
    with tempfile.NamedTemporaryFile(dir=cache, delete=False) as tmp:
        dest = Path(tmp.name)
    try:
        for base in ("https://deb.debian.org/debian",
                     "https://snapshot.debian.org/archive/debian/20261226T083000Z"):
            status = subprocess.run(["curl", "-fsSL", "--max-time", "180", "--retry", "2",
                                     f"{base}/{name}", "-o", dest])
            if status.returncode == 0:
                break
        status.check_returncode()
        verify(dest, sha)
        dest.replace(path)
    finally:
        dest.unlink(missing_ok=True)
    return path


def unpack(deb, root):
    # Unpack the payload only. Never run Debian maintainer scripts on the host.
    with subprocess.Popen(["ar", "p", deb, "data.tar.xz"], stdout=subprocess.PIPE) as ar:
        try:
            subprocess.run(["tar", "-xJf", "-", "-C", root, "./usr"],
                           stdin=ar.stdout, check=True)
        finally:
            ar.stdout.close()
        if ar.wait():
            raise RuntimeError(f"Cannot read {deb}")


def copy(src, dst, mode):
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src, dst)
    dst.chmod(mode)


def inspect(elf, option):
    return subprocess.check_output([READELF, "-W", option, elf], text=True,
                                   env={**os.environ, "LC_ALL": "C"})


def dependencies(dynamic):
    return re.findall(r"\(NEEDED\).*?\[(.*?)\]", dynamic)


def stage_globs(root, bundle):
    # GIO reads globs2 when the native mime.cache does not exist. Generate it
    # from Debian's database without executing an x86-64 package postinst.
    mime = Path("usr/share/mime")
    xml = ET.parse(root / mime / "packages/freedesktop.org.xml")
    (bundle / mime).mkdir(parents=True)
    with (bundle / mime / "globs2").open("w", encoding="utf-8") as f:
        for record in xml.getroot():
            for entry in record.findall("{*}glob"):
                flags = ":cs" if entry.get("case-sensitive") == "true" else ""
                weight = entry.get("weight", "50")
                print(f"{weight}:{record.attrib['type']}:{entry.attrib['pattern']}{flags}", file=f)


def stage(root, bundle, mesa, linux_control):
    # Keep helper executables at the absolute paths compiled into the engine.
    # WPE's helpers request /lib64/ld-linux..., the view uses a private loader.
    pending = [(MULTIARCH / rel, MULTIARCH / rel) for rel in HELPERS]
    pending.append((MULTIARCH / LOADER, Path("lib64") / LOADER))
    pending.append((MULTIARCH / LOADER, PRIVATE / LOADER))
    if mesa:
        # libglvnd reads the JSON and dlopens libEGL_mesa. No ELF linkage.
        copy(root / EGL_VENDOR, bundle / EGL_VENDOR, 0o644)
        pending.extend((MULTIARCH / name, PRIVATE / name) for name in EGL_MODULES)
        pending.append((DRI, DRI))
    if linux_control:
        pending.extend((p, p) for p in CONTROL)
    staged = set()
    if not linux_control:
        subprocess.run(["sh", HERE / "build-dns.sh", root, bundle], check=True)
        staged.add(DNS_MODULE)
        for name in dependencies(inspect(bundle / DNS_MODULE, "-d")):
            pending.append((MULTIARCH / name, PRIVATE / name))
    while pending:
        src, dst = pending.pop()
        if dst in staged:
            continue
        elf = root / src
        if not elf.resolve().is_relative_to(root.resolve()) or not elf.is_file():
            raise FileNotFoundError(f"Missing in sysroot: {src}")
        for name in dependencies(inspect(elf, "-d")):
            pending.append((MULTIARCH / name, PRIVATE / name))
        copy(elf, bundle / dst, 0o755)
        staged.add(dst)

    if PRIVATE / "libWPEWebKit-2.0.so.1" not in staged:
        raise RuntimeError("Expected helpers linked to WPE WebKit 2.0")
    for name in ("DejaVuSans", "DejaVuSansMono", "DejaVuSerif"):
        for style in ("", "-Bold"):
            ttf = name + style + ".ttf"
            copy(root / "usr/share/fonts/truetype/dejavu" / ttf,
                 bundle / PRIVATE / "fonts" / ttf, 0o644)
    copy(root / "usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
         bundle / PRIVATE / "fonts/wqy-microhei.ttc", 0o644)
    copy(HERE / "fonts.conf", bundle / PRIVATE / "etc/fonts.conf", 0o644)
    stage_globs(root, bundle)
    print(f"Staged {len(staged)} ELF files")


def check_network(bundle, os_root):
    # Neither GIO's loadable backend nor libc's name service backends are
    # selected by DT_NEEDED. Check the pinned target's exported entry points.
    for path, required in (
        (MULTIARCH / TLS_MODULE, {"g_io_gnutls_load", "g_io_gnutls_unload"}),
        (DNS_MODULE, {"_nss_lorica_gethostbyname2_r", "_nss_lorica_gethostbyname3_r"}),
    ):
        symbols = inspect(bundle / path, "--dyn-syms")
        exported = set(re.findall(r"\bGLOBAL\s+DEFAULT\s+\d+\s+(\w+)", symbols))
        if missing := required - exported:
            raise ValueError(f"/{path} lacks {', '.join(sorted(missing))}")
    if (bundle / NSS_CONFIG).read_text().split() != ["hosts:", "files", "lorica"]:
        raise ValueError(f"/{NSS_CONFIG} must select the LoricaOS host resolver")

    # The base OS owns the public roots. Do not copy a second trust store
    # into the overlay or accidentally validate against the build host's.
    if CA_FILE.encode() + b"\0" not in (bundle / PRIVATE / "libgnutls.so.30").read_bytes():
        raise ValueError(f"GnuTLS is missing the expected system trust path {CA_FILE}")
    manifest = (os_root / "rootfs.manifest").read_text()
    rows = (line.partition("#")[0].split() for line in manifest.splitlines())
    sources = [row[0] for row in rows if len(row) == 2 and row[1] == CA_FILE]
    if len(sources) != 1:
        raise ValueError(f"Expected one base rootfs entry for {CA_FILE}")
    store = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    store.load_verify_locations(cafile=os_root / sources[0])
    count = store.cert_store_stats()["x509_ca"]
    if not count:
        raise ValueError(f"No CA roots in {sources[0]}")
    print(f"Checked GIO TLS, LoricaOS DNS and {count} CA roots from the base manifest")


def check(bundle, view, mesa, linux_control):
    """Resolve dependencies against the overlay, never the host's /lib."""
    files = [p for p in bundle.rglob("*") if p.is_file() and p.stat().st_mode & 0o111]
    files.append(view)
    required = {PRIVATE / "libWPEWebKit-2.0.so.1", *(MULTIARCH / p for p in HELPERS)}
    if linux_control:
        required.update(CONTROL)
    else:
        required.add(DNS_MODULE)
    if mesa:
        if not (bundle / EGL_VENDOR).is_file():
            raise FileNotFoundError(f"Missing in guest: /{EGL_VENDOR}")
        required.add(DRI)
        required.update(PRIVATE / name for name in EGL_MODULES)
    for elf in files:
        data = inspect(elf, "-d")
        needed = dependencies(data)
        required.update(PRIVATE / name for name in needed)
        if elf.parent == bundle / PRIVATE:
            soname = re.search(r"\(SONAME\).*?\[(.*?)\]", data)
            if not soname or soname[1] != elf.name:
                raise ValueError(f"Library SONAME does not match {elf.name}")
        interp = re.search(r"Requesting program interpreter: (.*?)\]", inspect(elf, "-l"))
        if interp:
            required.add(Path(interp[1]).relative_to("/"))
        if elf == view and ("libWPEWebKit-2.0.so.1" not in needed or not interp):
            raise ValueError(f"{view} must be dynamically linked to WPE WebKit 2.0")
    for path in sorted(required):
        if not (bundle / path).is_file() or not ((bundle / path).stat().st_mode & 0o111):
            raise FileNotFoundError(f"Missing or nonexecutable in guest: /{path}")
    if not linux_control:
        check_network(bundle, HERE.parents[2])
    print(f"Checked {len(files)} ELFs including {view.name}")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("out", type=Path, help="new directory for sysroot/ and bundle/")
    cli.add_argument("--cache", type=Path, help="directory for verified .deb files")
    cli.add_argument("--offline", action="store_true", help="use cached packages only")
    cli.add_argument("--mesa", action="store_true", help="include or check the software EGL driver")
    cli.add_argument("--linux-control", action="store_true",
                     help="separate Linux QEMU control with Mesa, BusyBox and Linux process helpers")
    cli.add_argument("--check-view", type=Path, help="verify a built view with an existing bundle")
    args = cli.parse_args()
    mesa = args.mesa or args.linux_control
    if args.check_view:
        check(args.out / "bundle", args.check_view, mesa, args.linux_control)
        return
    if args.out.exists():
        cli.error("Use a new output directory, so stale libraries cannot satisfy dependencies")
    cache = args.cache or args.out.parent / "debs"
    cache.mkdir(parents=True, exist_ok=True)
    lines = (HERE / "debian-amd64.lock").read_text().splitlines()
    if mesa:
        lines.extend((HERE / "mesa-amd64.lock").read_text().splitlines())
    if args.linux_control:
        lines.extend((HERE / "linux-control-amd64.lock").read_text().splitlines())
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        debs = list(pool.map(lambda line: package(line, cache, args.offline), lines))
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.out.parent) as tmp:
        work = Path(tmp) / "work"
        root = work / "sysroot"
        root.mkdir(parents=True)
        for deb in debs:
            unpack(deb, root)
        stage(root, work / "bundle", mesa, args.linux_control)
        work.rename(args.out)


if __name__ == "__main__":
    main()
