#!/usr/bin/env python3
"""Test a LoricaOS server ISO across an isolated Linux router and service VM.

Supply --apks DIR with the four pinned Alpine v3.22 x86-64 packages below.
No user networking, host services, bridges, external traffic or downloads.
"""
import argparse
import gzip
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import time

from qemu_guest import machine, qemu


# Only the fixture guests use these packages. Never extract into the OS tree.
APKS = {
    "linux-virt-6.12.121-r0.apk": "9fb55796e55bf43b9e25be9a30dc91c44b99b9a5242f7a69cfa9fad318653257",
    "musl-1.2.5-r13.apk": "359890bc7c4dc5fee7a85192de60a471c987e4664767288578beca60a44db2c8",
    "busybox-1.37.0-r21.apk": "24beea10e625112dce3cec6cfedffa016416e5ad6a24abb81ab90563fc814f05",
    "python3-3.12.16-r0.apk": "4bd1bf5b980cdf906c04a507258cfae8b44b3070d82b7c4cbf77ef2552bbdb06",
}


def initrd(apks, work):
    root = work / "initrd"
    for folder in ("bin", "lib", "usr/bin", "usr/lib", "proc", "sys", "dev", "tmp"):
        (root / folder).mkdir(parents=True, exist_ok=True)
    required = {"bin/busybox", "lib/ld-musl-x86_64.so.1", "lib/libc.musl-x86_64.so.1",
                "usr/bin/python3.12", "usr/lib/libpython3.12.so.1.0"}
    for name, digest in APKS.items():
        archive = apks / name
        if hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
            raise ValueError(f"unexpected Alpine package: {archive}")
        with tarfile.open(archive, ignore_zeros=True) as tar:
            for entry in tar:
                if entry.name == "boot/vmlinuz-virt":
                    (work/"kernel").write_bytes(tar.extractfile(entry).read())
                elif entry.name.endswith("/ethernet/intel/e1000/e1000.ko.gz"):
                    (root/"nic.ko").write_bytes(gzip.decompress(tar.extractfile(entry).read()))
                elif entry.name in required or entry.name.startswith("usr/lib/python3.12/"):
                    tar.extract(entry, root, filter="data")
    shutil.copy2(Path(__file__).with_name("routed_peer.py"), root / "peer.py")
    (root / "init").write_text("""#!/bin/busybox sh
set -e
/bin/busybox mount -t proc proc /proc
/bin/busybox mount -t sysfs sysfs /sys
/bin/busybox mount -t devtmpfs devtmpfs /dev
/bin/busybox insmod /nic.ko
exec /usr/bin/python3.12 -Bu /peer.py
""")
    (root / "init").chmod(0o755)
    names = ["./"+str(p.relative_to(root)) for p in root.rglob("*")]
    with (work / "peer.cpio").open("wb") as out:
        subprocess.run(["cpio", "-o", "-0", "-H", "newc"], cwd=root, stdout=out,
                       input=os.fsencode("\0".join(names)+"\0"), check=True)


def ethernet(link, model, server=False):
    backend = (f"stream,id=n{link},addr.type=unix,addr.path=../lan{link},"
               f"server={'on' if server else 'off'}")
    mac = f"52:54:00:10:0{int(server)}:0{link}"
    return ["-netdev", backend, "-device", f"{model},id=card{link},netdev=n{link},mac={mac}"]


def peer(work, role):
    command = ["qemu-system-x86_64", "-machine", "q35", "-cpu", "max", "-m", "384M",
               "-nodefaults", "-nic", "none", "-kernel", "../kernel",
               "-initrd", "../peer.cpio", "-append",
               "console=ttyS0 rdinit=/init loglevel=3 panic=1 FIXTURE="+role]
    for link in ((1, 2, 3) if role == "router" else (3,)):
        command.extend(ethernet(link, "e1000", server=role == "router"))
    return machine(work/role, role, command)


def wait(log, offset, *markers, timeout=30):
    until = time.monotonic()+timeout
    while time.monotonic() < until:
        text = log.read_bytes()[offset:].decode(errors="replace")
        if "PANIC" in text or "Traceback" in text:
            break
        if all(marker in text for marker in markers):
            return
        time.sleep(.1)
    raise RuntimeError(f"{log.name}: expected {markers} after {offset}:\n{text[-900:]}")


def exercise(vm, server):
    def command(line, expected, timeout=12):
        vm.offset = vm.log.stat().st_size
        vm.line(line)
        vm.expect(expected, timeout)
        vm.expect("~#", timeout)

    def transfer(n, lan):
        source = f"10.8.{lan}.15"
        gateway = f"10.8.{lan}.1"
        dns = f"198.51.100.{52+lan}"
        command("ip route get 198.51.100.80", f"via {gateway} dev eth{lan-1} src {source}")
        command("cat /etc/resolv.conf", f"nameserver {dns}")
        mark = server.log.stat().st_size
        command(f"curl -q -v -m30 -o b{n} bulk.test/{n}", "HTTP/1.0 200 OK", 35)
        wait(server.log, mark, f"DNS {dns} {source}", f"GET /{n} {source}", timeout=4)
        command(f"curl -q -m30 --upload-file b{n} bulk.test/{n}", f"verified /{n}", 35)
        wait(server.log, mark, f"PUT /{n} {source}", timeout=4)
        print(f"PASS {n}: {source} via {gateway}, DNS {dns}, 2 MiB GET and verified PUT")

    def link(lan, up):
        start = vm.log.stat().st_size
        reply = vm.command(f"set_link card{lan} " + ("on" if up else "off"))
        if b"Error" in reply or b"not found" in reply:
            raise RuntimeError(reply)
        expected = f"10.8.{lan}.15/24 gw 10.8.{lan}.1" if up else "0.0.0.0/0 gw 0.0.0.0"
        wait(vm.log, start, f"configured: {expected} dev eth{lan-1}", timeout=10)

    def metric(value):
        vm.offset = vm.log.stat().st_size
        vm.line(f"netprofile dev eth1 metric {value}")
        vm.expect("admin password:", 10)
        vm.keys(":administrator", "ret")  # public live-media fixture
        vm.expect("Saved.", 10)
        vm.expect("configured: 10.8.2.15/24 gw 10.8.2.1 dev eth1", 10)
        command("netprofile dev eth1", f"Route metric: {value}")

    wait(vm.log, 0, "login:", "acquired 10.8.1.15/24 gw 10.8.1.1",
         "acquired 10.8.2.15/24 gw 10.8.2.1")
    vm.keys(":live", "ret")
    vm.expect("password:", 10)
    vm.keys(":live", "ret")
    vm.expect("~#", 10)
    wait(vm.log, 0, "[CHRONOS] time synced: 2031-01-01")
    wait(server.log, 0, "SNTP 10.8.", timeout=3)
    command("date", "2031")
    print("PASS: dual DHCP, routed SNTP and independent guest date")
    command("ip route get 10.8.2.1", "dev eth1 src 10.8.2.15")
    transfer(1, 1)
    link(1, False)
    transfer(2, 2)
    link(1, True)
    transfer(3, 1)
    link(2, False)
    link(1, False)
    command("wc -c /etc/resolv.conf", "\r\n0\r\n")
    command("ip route get 198.51.100.80", "ip: route lookup: Host is unreachable")
    link(2, True)
    transfer(4, 2)
    link(1, True)
    metric(25)
    command("ip route get 10.8.1.1", "dev eth0 src 10.8.1.15")
    transfer(5, 2)
    metric(100)
    transfer(6, 1)
    if b"PANIC" in vm.log.read_bytes():
        raise RuntimeError("guest panic")


def run(args, work):
    initrd(args.apks, work)
    for role in ("router", "server", "lorica"):
        (work/role).mkdir()
    with peer(work, "router") as (router, _):
        router.expect("router ready", 25)
        with peer(work, "server") as (server, _):
            server.expect("server ready", 25)
            options = ["-cdrom", str(args.iso.resolve()), "-boot", "order=d",
                       *ethernet(1, "virtio-net-pci"), *ethernet(2, "e1000")]
            with qemu(work/"lorica", "lorica", options) as vm:
                exercise(vm, server)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--apks", type=Path, required=True)
    parser.add_argument("--captures", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        try:
            run(args, work)
        finally:
            if args.captures:
                args.captures.mkdir(parents=True, exist_ok=True)
                for log in work.glob("*/*.log"):
                    shutil.copy2(log, args.captures)
