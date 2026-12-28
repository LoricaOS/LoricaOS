#!/usr/bin/env python3
"""Boot a disposable Stride desktop, never writing to the supplied images."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
from urllib.parse import urlsplit

QA = Path(__file__).resolve().parent
PORT = QA.parent
OS = PORT.parents[1]

NATIVE = ("native", "native-live", "browser")
LIVE = ("live", "native-live")
SITE = {name: digest for digest, name in (line.split() for line in
        (PORT/"control/inputs.sha256").read_text().splitlines()) if name != "linux"}

# SHA-256 of the visible RGB interior of the approved WPE 2.54.6 fixture.
# This lets the native guest pass without copying a reference frame into it.
INTERIOR = 'b160d324479caf5fdef91fd2961ca78e5bd353e06adc1b750c4b2b34f52e5cae'


def run(*args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


def overlay(a, work):
    root = work / "overlay"
    native = a.mode in NATIVE
    if native:
        if not a.runtime or (a.mode == "native" and not a.site):
            raise ValueError("Native mode requires --runtime, plus --site when offline")
        if a.mode != "native" and a.site:
            raise ValueError("A live native run takes no local site")
        view = a.view or a.runtime/"lantern-view"
        if a.fault_recovery:
            # This view and its matching extension exist only in the new
            # local test build. Never modify the supplied runtime.
            view = work/"fault-view"
            run("sh", PORT/"view/build.sh", env=dict(os.environ,
                SYSROOT=str(a.runtime.resolve()/"sysroot"), OUT=str(view),
                QA_FAULT_EXTENSION=str(work/"fault.so")))
        run(sys.executable, PORT/"engine/stage.py", "--mesa", "--check-view", view, a.runtime)
        shutil.copytree(a.runtime/"bundle", root)
        # Reused runtime bundles may carry an older font configuration.
        # Use the current one in this disposable image; leave the runtime intact.
        fonts = root/"lib/lantern/etc/fonts.conf"
        if fonts.exists():
            shutil.copyfile(PORT/"engine/fonts.conf", fonts)
        if a.fault_recovery:
            extensions = root/"lib/lantern/qa"
            extensions.mkdir()
            shutil.copy(work/"fault.so", extensions)
        if a.mode == "native":
            (root/"lantern-site").mkdir()
            for name, digest in SITE.items():
                f = a.site/name
                if hashlib.sha256(f.read_bytes()).hexdigest() != digest:
                    raise ValueError(f"Unrecognized site input: {name}")
                shutil.copy(f, root/"lantern-site"/name)
    apps = root / "bin"
    apps.mkdir(parents=True, exist_ok=True)
    caps = root/"etc/aegis/caps.d"
    caps.mkdir(parents=True)
    service = root/"etc/vigil/services/lantern-qa"
    service.mkdir(parents=True)
    for k, v in (("policy", "oneshot"), ("cmdline", "lantern_qa"), ("user", "root"),
                 ("run", "/bin/lantern-qa"), ("mode", "graphical")):
        (service/k).write_text(v + "\n")
    shutil.copy(PORT/"shell/lantern.elf", apps/"lantern-shell")
    programs = ["lantern-qa", "lantern-shell"]
    sources = [QA/"request.c", PORT/"view/frame.c"]
    if native:
        shutil.copy(PORT/"shell/launcher.elf", apps/"lantern")
        shutil.copy(view, apps/"lantern-view")
        programs.extend(("lantern", "lantern-view", "WPEWebProcess", "WPENetworkProcess", "WPEGPUProcess"))
        (caps.parent/"anchors").write_text("/lib64\n/usr/lib/x86_64-linux-gnu/wpe-webkit-2.0\n")
        sources = [QA/"native.c"]
        if a.mode == "browser":
            url = a.url if a.url is not None else "https://example.com/"
            if a.soak:
                import fixture
                url = fixture.HOME
            if (not url.startswith("https://") or not urlsplit(url).hostname
                    or len(url.encode()) >= 1024 or any(c.isspace() or ord(c) < 32 for c in url)):
                raise ValueError("Use an HTTPS URL shorter than 1024 bytes")
            (root/"etc/lantern-url").write_text(url + "\n")
            # Discard the demo site's fixed address in the disposable image.
            hosts = "127.0.0.1 localhost\n"
            sources.append("-DLANTERN_BROWSER")
            if a.soak:
                sources.append("-DLANTERN_SOAK")
                if getattr(a, "allday", False):
                    sources.append("-DLANTERN_ALLDAY")
                if a.fault_recovery:
                    sources.append("-DLANTERN_FAULT_TEST")
                hosts += "10.0.2.100 atlas.test birch.test\n"
                (root/"etc/nsswitch.conf").write_text("hosts: files\n")
                store = root/fixture.CA.lstrip("/")
                store.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(a.credentials/"ca.pem", store)
                shutil.copy(QA/"fixture.py", work/"fixture.py")
            (root/"etc/hosts").write_text(hosts)
        if a.mode == "native-live":
            sources.extend(("-DNATIVE_LIVE", QA/"live.c"))
    else:
        (work/"relay.py").symlink_to(QA/"relay.py")
        if a.mode == "live":
            sources.extend(("-DLIVE_FETCH", QA/"live.c"))
    run(a.cc, "-static", "-O2", "-Wall", "-Wextra", "-Werror", *sources, "-o", apps/"lantern-qa")
    for name in programs:
        rights = ""
        if name == "lantern-qa":
            rights = " CAP_DELEGATE" if native else " NET_SOCKET"
        if a.mode == "browser" and name in ("lantern-qa", "lantern", "WPENetworkProcess"):
            rights += " NET_SOCKET"
        (caps/name).write_text("service" + rights + "\n")
    return root


def media(a, work):
    root = overlay(a, work)
    # Split boot media from the large test root. The normal installer and
    # its recovery image never receive the experimental runtime.
    tree = work/"cd"
    base = a.build/"desktop-isodir"
    shutil.copytree(base, tree, ignore=shutil.ignore_patterns("rootfs.img", "esp.img", "iwlwifi.ucode"))
    kernel = tree/"boot/aegis.elf"
    if a.kernel:
        shutil.copyfile(a.kernel, kernel)
    digest = hashlib.blake2b(kernel.read_bytes()).hexdigest()
    (tree/"boot/limine/limine.conf").write_text(
        "timeout: 0\nhash_mismatch_panic: yes\n\n/Lantern QA\n    protocol: limine\n"
        f"    path: boot():/boot/aegis.elf#{digest}\n"
        "    cmdline: boot=graphical lantern_qa proc_trace aegis_live=1\n")
    image = work/"disk.img"
    run(sys.executable, OS/"tools/build-install-media.py", "--expand", base/"boot/rootfs.img", image)
    files = sorted(root.rglob("*"))
    size = image.stat().st_size + sum(4096 + f.stat().st_size for f in files)
    size = (size + (1<<20) - 1) >> 20
    if a.mode in NATIVE:
        size += 256  # MiB of workspace beyond the runtime on the disposable disk
        with image.open("r+b") as disk:
            disk.truncate(size << 20)
        run("e2fsck", "-pf", image)
        run("resize2fs", image, f"{size}M")
    lines = ["rm /etc/hosts"] if a.mode == "browser" else []
    if a.soak:
        import fixture
        lines.append("rm " + fixture.CA)
    for f in files:
        name = "/" + str(f.relative_to(root))
        if not re.fullmatch(r'/[a-zA-Z0-9@+_.,/-]+', name) or f.is_symlink():
            raise ValueError(name)
        if f.is_dir():
            lines.append("mkdir " + name)
        else:
            mode = "0100755" if f.stat().st_mode & 0o111 else "0100644"
            lines += [f'write "overlay{name}" {name}', f"sif {name} mode {mode}",
                      f"sif {name} uid 0", f"sif {name} gid 0"]
    if a.mode in NATIVE:
        # Helpers have a stock Debian interpreter and no private RPATH.
        lines.append("symlink /lib/x86_64-linux-gnu /lib/lantern")
    (work/"commands").write_text("\n".join(lines) + "\n")
    result = run("debugfs", "-w", "-f", "commands", image, cwd=work, text=True,
                 stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    for line in result.stderr.splitlines():
        if not line.startswith("debugfs ") and "directory already exists" not in line:
            raise RuntimeError(line)
    run("e2fsck", "-fn", image)
    iso = work/"guest.iso"
    run("xorriso", "-as", "mkisofs", "-R", "-r", "-J", "-b", "boot/limine/limine-bios-cd.bin",
        "-no-emul-boot", "-boot-load-size", "4", "-boot-info-table",
        "--efi-boot", "boot/limine/uefi-boot.img", "-efi-boot-part", "--efi-boot-image",
        "--protective-msdos-label", tree, "-o", iso, stderr=subprocess.DEVNULL)
    run(a.build/"limine", "bios-install", iso, stderr=subprocess.DEVNULL)
    print("Kernel", hashlib.sha256(kernel.read_bytes()).hexdigest(), flush=True)


def verify(work, mode):
    # The standard 1280x800 Stride profile centers this fixed-size view.
    # Skip the compositor's rounded corners, and keep the cursor off the page.
    ppm = (work/"shot.ppm").read_bytes().split(b"\n", 3)
    if ppm[:3] != [b"P6", b"1280 800", b"255"] or len(ppm[3]) != 1280*800*3:
        raise RuntimeError("Unexpected display geometry")
    screen = ppm[3]
    rows = []
    for y in range(400):
        start = ((210+y)*1280 + 320)*3
        rows.append(screen[start:start+640*3])
    log = (work/"vm.log").read_text(errors="replace")
    if mode in LIVE:
        if any(f"HTTPS 200 https://example.com/{path} (" not in log for path in ("", "s.js")):
            raise RuntimeError("Incomplete live fetch")
    if mode in NATIVE:
        if "[lantern-view] WPE snapshot 640x400 ready" not in log:
            raise RuntimeError("No native WebKit snapshot")
        interior = b"".join(row[36:-36] for row in rows)
        if hashlib.sha256(interior).hexdigest() != INTERIOR:
            raise RuntimeError("Native view differs from the WPE reference")
        if any((work/name).exists() for name in ("received.frame", "relay.py", "relay.log")):
            raise RuntimeError("Unexpected relay artifact in a native run")
        if "Aegis masked spawn" not in log or "Aegis baseline verified (5 capabilities)" not in log:
            raise RuntimeError("Unverified Aegis process confinement")
        if "[SIG]" in log or "[PANIC]" in log or "[MMAP] OOM" in log:
            raise RuntimeError("Guest reported a fault or exhausted its mappings")
        broker = re.search(r'Aegis masked spawn pid=(\d+) ', log)
        parent = re.search(r'\[PROC\] exec pid=(\d+) ppid=(\d+) /bin/lantern-view\b', log)
        if not broker or not parent or parent[2] != broker[1]:
            raise RuntimeError("No view started by the confined launcher")
        children = {parent[1]}
        for helper in ("WPENetworkProcess", "WPEWebProcess"):
            child = re.search(rf'exec pid=(\d+) ppid={parent[1]} /usr/lib/[^\n]+/{helper}\b', log)
            if not child or child[1] in children:
                raise RuntimeError(f"No native {helper} launched by the view")
            children.add(child[1])
        for pid in children:
            if not re.search(rf'\[PROC\] exit pid={pid} ', log) or f"[SIGNAL] pid={pid} " in log:
                raise RuntimeError(f"Unclean WebKit process exit (pid {pid})")
        if "[LANTERN] received frame 640x400" not in log:
            raise RuntimeError("No frame displayed by Lantern")
        for name, digest in SITE.items():
            suffix = "" if name == "index.html" else name
            if f"[lantern-view] served lantern://example.com/{suffix} {digest}" not in log:
                raise RuntimeError(f"Missing or changed native response for {name}")
        print("Matched native subprocesses, source hashes and all 246400 interior pixels.")
        return
    sys.path.insert(0, str(PORT / "control"))
    from protocol import EXPECTED
    frame = (work/"received.frame").read_bytes()
    if hashlib.sha256(frame).hexdigest() != EXPECTED:
        raise RuntimeError("WPE frame changed. Inspect the site and snapshot before updating the reference.")
    for y, row in enumerate(rows):
        bgra = frame[16+y*2560:16+(y+1)*2560]
        rgb = bytearray(1920)
        for channel in range(3):
            rgb[channel::3] = bgra[2-channel::4]
        if row[36:-36] != rgb[36:-36]:
            raise RuntimeError(f"Lumen and WPE differ at row {y}")
    print("Matched all 246400 interior pixels of the WPE frame.")


def boot(a, work):
    nic = "none"
    if a.soak:
        nic = ("user,model=e1000,ipv6=off,restrict=on,"
               f"guestfwd=tcp:10.0.2.100:443-cmd:python3 -B fixture.py {a.credentials}")
    elif a.mode in ("browser", "native-live"):
        nic = "user,model=e1000,ipv6=off"
    elif a.mode not in NATIVE:
        restrict = "off" if a.mode == "live" else "on"
        nic = (f"user,model=e1000,ipv6=off,restrict={restrict},"
               "guestfwd=tcp:10.0.2.100:9923-cmd:python3 relay.py")
    cmd = ["qemu-system-x86_64", "-machine", "q35", "-cpu", "max", "-smp", "2",
           "-m", str(a.ram or 3072), "-vga", "std", "-nic", nic,
           "-object", "rng-random,id=rng0,filename=/dev/urandom",
           "-device", "virtio-rng-pci,rng=rng0", "-boot", "order=d", "-cdrom", "guest.iso",
           "-drive", "file=disk.img,if=none,id=root,format=raw,snapshot=on",
           "-device", "virtio-blk-pci,drive=root"]
    if a.soak:
        from soak import check_soak
        check_soak(work, cmd, a.cycles or 2, a.fault_recovery)
        return
    cmd.extend(("-serial", "file:vm.log", "-no-reboot"))
    log = work/"vm.log"
    log.touch()
    env = os.environ.copy()
    if a.mode not in NATIVE:
        env.update(LANTERN_MODE=a.mode, CONTROL_DIR=str(a.control.resolve()))
    if a.show:
        print("Preview only. Close QEMU to exit. Logs in", work, flush=True)
        run(*cmd, "-monitor", "none", cwd=work, env=env)
        return
    cmd.extend(("-display", "none", "-monitor", "stdio"))
    with subprocess.Popen(cmd, cwd=work, env=env, stdin=subprocess.PIPE,
                          stdout=subprocess.DEVNULL) as vm:
        try:
            if a.mode == "browser":
                from browser import check_browser
                check_browser(vm, work, a.exercise, a.recovery)
                return
            until = time.monotonic()+170
            while time.monotonic() < until:
                data = log.read_bytes()
                if vm.poll() is not None:
                    raise RuntimeError("QEMU exited before presentation")
                if any(s in data for s in (b"[LANTERN] received frame", b"[PANIC]", b"ERROR **:",
                                           b"[VIGIL-ERROR] lantern-qa", b"[LANTERN] Renderer",
                                           b"[LANTERN-QA] two-guest render failed", b"[LANTERN-QA] native fetch",
                                           b"[LANTERN-QA] confined spawn", b"[lantern-view] Load failed",
                                           b"[lantern-view] Web process terminated", b"[LANTERN] Timed out",
                                           b"[lantern-view] Missing ", b"[SIG] pid ",
                                           b"[lantern-view] Aegis capability check failed")):
                    break
                time.sleep(.2)
            vm.stdin.write(b"mouse_move 480 250\n")
            vm.stdin.flush()
            # Give the helpers time to close their IPC endpoints, including
            # on slower emulated CPUs. Require actual process exits below.
            time.sleep(1.5)
            if a.mode in NATIVE and b"[LANTERN] received frame" in data:
                until = time.monotonic() + 8
                while time.monotonic() < until:
                    logs = log.read_bytes()
                    helpers = re.findall(rb"\[PROC\] exec pid=(\d+) [^\n]+/WPE(?:Web|Network)Process\b", logs)
                    if len(helpers) == 2 and all(b"[PROC] exit pid=" + pid + b" " in logs for pid in helpers):
                        break
                    time.sleep(.2)
            vm.communicate(b"screendump shot.ppm\nquit\n", timeout=10)
        finally:
            if vm.poll() is None:
                vm.kill()
    data = log.read_bytes()
    if b"[PANIC]" in data or b"[LANTERN] received frame 640x400" not in data:
        raise RuntimeError(f"{a.mode} failed to present a frame. See {log}")
    verify(work, a.mode)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("mode", choices=[*NATIVE, "relay", "live"])
    p.add_argument("output", type=Path, help="new directory for test media, logs and shot.ppm")
    p.add_argument("--build", type=Path, default=OS/"build", help="v2 desktop build directory")
    p.add_argument("--kernel", type=Path, help="optional local test kernel")
    p.add_argument("--control", type=Path, default=OS/"build/lantern/control")
    p.add_argument("--site", type=Path, help="directory containing pinned index.html and s.js")
    p.add_argument("--runtime", type=Path, help="staged native --mesa directory with lantern-view")
    p.add_argument("--view", type=Path, help="use a separately built lantern-view with --runtime")
    p.add_argument("--cc", default=os.getenv("MUSL_CC", str(OS/"build/musl-dynamic/usr/bin/musl-gcc")))
    scenarios = p.add_mutually_exclusive_group()
    scenarios.add_argument("--fault-recovery", action="store_true",
                           help="build isolated local media for crash and stall tests")
    scenarios.add_argument("--soak", action="store_true", help="exercise offline HTTPS fixtures")
    p.add_argument("--cycles", type=int, help="ten navigations per soak cycle (default 2, minimum 2)")
    p.add_argument("--ram", type=int, choices=(2048, 3072), help="soak guest RAM in MiB (default 3072)")
    scenarios.add_argument("--recovery", action="store_true",
                           help="test a failed DNS lookup, a successful navigation and reload")
    scenarios.add_argument("--exercise", action="store_true",
                   help="drive the default browser through cross-site navigation, typing and scrolling")
    p.add_argument("--url", help="initial HTTPS address in a new browser image")
    p.add_argument("--show", action="store_true", help="open a QEMU window instead of checking a screenshot")
    p.add_argument("--live-media", type=Path, help="reuse guest.iso and disk.img from a previous live run")
    args = p.parse_args()
    if args.fault_recovery:
        if args.view or args.cycles is not None:
            p.error("--fault-recovery builds its own test view and has a fixed workload")
        args.soak = True
    if args.view and (not args.runtime or args.mode not in NATIVE):
        p.error("--view requires a native runtime")
    if args.soak and (args.mode != "browser" or args.show or args.url is not None or args.live_media):
        p.error("--soak requires new automated browser media with local fixtures")
    if not args.soak and (args.cycles is not None or args.ram):
        p.error("--cycles and --ram require --soak")
    if args.cycles is not None and args.cycles < 2:
        p.error("Use at least two cycles for warm-up and measurement")
    if (args.exercise or args.recovery) and (args.mode != "browser" or args.show or args.url):
        p.error("Browser scenarios need an automated run starting at Example Domain")
    if args.url is not None and (args.mode != "browser" or args.live_media):
        p.error("--url is only valid when building new browser media")
    if args.live_media and (args.mode not in (*LIVE, "browser") or args.kernel or args.runtime or args.site):
        p.error("--live-media requires live mode with the kernel and applications already on the media")
    out = args.output.resolve()
    out.mkdir(parents=True)
    if args.soak:
        import fixture
        with tempfile.TemporaryDirectory(dir="/tmp") as keys:
            args.credentials = Path(keys)
            try:
                fixture.prepare(args.credentials)
                media(args, out)
            except Exception as error:
                (out/"results.json").write_text(json.dumps(dict(passed=False, error=str(error))) + "\n")
                raise
            boot(args, out)
        print("PASS", args.mode, "fault recovery" if args.fault_recovery else "soak")
        sys.exit(0)
    if args.live_media:
        for name in ("guest.iso", "disk.img"):
            (out/name).symlink_to((args.live_media/name).resolve(strict=True))
        if args.mode == "live":
            (out/"relay.py").symlink_to(QA/"relay.py")
    else:
        media(args, out)
    boot(args, out)
    if not args.show:
        print("PASS", args.mode)
