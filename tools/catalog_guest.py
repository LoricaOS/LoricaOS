"""End-to-end Herald check on test-installer.py's disposable disk."""
import os
import subprocess
import time

from desktop_packages import inventory


def file_bytes(image, path):
    result = subprocess.run(["debugfs", "-R", f"dump /{path} /dev/stdout", image],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True,
                            env=dict(os.environ, LC_ALL="C", DEBUGFS_PAGER="cat"))
    if b"File not found" in result.stderr:
        return None
    if b"while " in result.stderr or b"error" in result.stderr.lower():
        raise RuntimeError(result.stderr.decode(errors="replace"))
    return result.stdout


def database(image):
    rows = file_bytes(image, "etc/aegis/herald/db").decode().splitlines()
    db = {row.split("\t")[0]: row for row in rows}
    assert len(rows) == len(db), "duplicate installed package"
    return db


def compare_desktop(directory, iso, installed):
    reference = directory / "desktop.img"
    subprocess.run(["xorriso", "-osirrox", "on", "-indev", iso,
                    "-extract", "/boot/rootfs.img", reference], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    expected = database(reference)
    actual = database(installed)
    assert actual.keys() == set(inventory()) | {"desktop", "loricaos-release"}, actual.keys()
    count = 0
    for name in inventory():
        assert expected[name] == actual[name], f"{name}: mismatched version or archive hash"
        owner = f"etc/aegis/herald/owners/{name}.list"
        paths = file_bytes(reference, owner)
        assert paths and paths == file_bytes(installed, owner), owner
        for path in paths.decode().splitlines():
            payload = file_bytes(reference, path)
            assert payload is not None and payload == file_bytes(installed, path), path
            count += 1
    assert file_bytes(installed, "etc/aegis/herald/owners/desktop.list") == b""
    print(f"catalog: PASS ({count} desktop files, ownership lists and package records match ISO)")


def login(vm):
    vm.expect("login:", 60)
    vm.keys(":river", "ret")
    vm.expect("password:", 8)
    vm.keys(":testpass", "ret")
    vm.expect("~#", 10)


def herald(vm, command, result):
    vm.line("herald " + command)
    vm.expect("admin password:", 8)
    vm.keys(":testpass", "ret")
    vm.expect(result, 60)
    vm.expect("~#", 10)
    time.sleep(.2)


def run_update(vm, different_kernel):
    # Each exec (updater, sync, upgrade, and only on success, finalize)
    # authenticates independently. No elevated test shell.
    vm.line("lorica-update")
    for _ in range(3):
        vm.expect("admin password:", 20)
        vm.keys(":testpass", "ret")
    vm.expect("installed system package loricaos-release", 60)
    if different_kernel:
        vm.expect("a different kernel requires new UEFI installation media", 60)
        vm.expect("herald recover rollback", 5)
    else:
        vm.expect("admin password:", 60)
        vm.keys(":testpass", "ret")
        vm.expect("system update complete", 30)
        vm.expect("lorica-update: update complete; installed kernel unchanged", 10)
    vm.expect("~#", 10)


def esp_bytes(disk):
    with disk.open("rb") as f:
        f.seek(1 << 20)
        return f.read(8 << 20)


def test_catalog(directory, args, boot, check_disk):
    disk = directory / "disk.raw"
    sector = 4096 if args.nvme4k else 512
    original = directory / "root.ext2"
    esp = esp_bytes(disk)
    state = "etc/aegis/herald/transaction/state"
    marker = "etc/aegis/update/pending"
    document = "home/river/untitled.txt"

    def release_record(fs):
        return (database(fs)["loricaos-release"], file_bytes(fs, "etc/lorica-version"),
                file_bytes(fs, "etc/lorica-release"), file_bytes(fs, "etc/aegis/update/aegis.elf"))

    def checkpoint(desktop=False, pending=False):
        fs = check_disk(directory, disk, sector, False, desktop)
        assert esp_bytes(disk) == esp, "installed EFI partition changed"
        assert file_bytes(fs, document) == b"riverdocument\n", "user document changed"
        assert file_bytes(fs, state) == (b"pending-kernel\nschema=1\n" if pending else None)
        if pending:
            assert file_bytes(fs, marker)
        else:
            assert file_bytes(fs, marker) is None
        return release_record(fs)

    before = release_record(original)
    assert file_bytes(original, "etc/herald/sources.list") == b"file:///catalog stable main\n"
    assert before[1] == b"0.0.0\n" and before[3] and file_bytes(original, "bin/bastion") is None

    # Stop at the real handoff to lorica-update before trying a full update.
    with boot(directory, args, False) as vm:
        login(vm)
        vm.line("echo riverdocument > untitled.txt")
        vm.expect("untitled.txt", 10)
        vm.expect("~#", 10)
        herald(vm, "sync", f"synced {len(inventory(True)) + 2} packages")
        herald(vm, "upgrade loricaos-release", "installed system package loricaos-release")
        vm.keys(":sync", "ret")
        time.sleep(.6)
    staged = checkpoint(pending=True)
    assert all(new and new != old for old, new in zip(before[:3], staged[:3]))
    assert staged[3] and (staged[3] != before[3]) == args.expect_kernel_change, "wrong test kernel"
    print("catalog: update pending across power-off; document and ESP intact")

    with boot(directory, args, False) as vm:
        login(vm)
        herald(vm, "recover rollback", "system update rollback")
    assert checkpoint() == before
    print("catalog: PASS (interrupted upgrade rolled back, release files and user document verified)")

    with boot(directory, args, False) as vm:
        login(vm)
        run_update(vm, args.expect_kernel_change)
    assert checkpoint(pending=args.expect_kernel_change) == staged
    if args.expect_kernel_change:
        with boot(directory, args, False) as vm:
            login(vm)
            herald(vm, "recover rollback", "system update rollback")
        assert checkpoint() == before
        print("catalog: PASS (different kernel refused; rollback preserved the ESP and user document)")
    else:
        print("catalog: PASS (same-kernel upgrade finalized; ESP and user document unchanged)")

    with boot(directory, args, False) as vm:
        login(vm)
        vm.line("cat untitled.txt")
        vm.expect("riverdocument", 10)
        vm.expect("~#", 10)
        herald(vm, "install desktop", "installed system package desktop")
        herald(vm, "install lumen-snake", "installed system package lumen-snake")
        herald(vm, "remove lumen-snake", "removed lumen-snake")
        vm.keys(":sync", "ret")
        time.sleep(.6)
    assert checkpoint(desktop=True) == (before if args.expect_kernel_change else staged)
    installed = directory / "root.ext2"
    for path in ("apps/snake/snake", "apps/snake/app.ini", "apps/snake/icon.png",
                 "etc/aegis/caps.d/snake", "etc/aegis/herald/owners/lumen-snake.list"):
        assert file_bytes(installed, path) is None, path
    print("catalog: PASS (optional install and removal)")
    compare_desktop(directory, args.catalog_desktop, installed)

    with boot(directory, args, False) as vm:
        vm.expect("[BASTION] greeter ready", 60)
        vm.keys(":river", "tab", ":testpass", "ret")
        vm.expect("[LUMEN] ready", 15)
        vm.expect("[DOCK] ready", 10)
        vm.keys("alt-spc", ":files", "ret")
        vm.expect("[FILES] connected", 8)
        vm.expect("cwd=/home/river", 5)
        assert b"item=installer" not in vm.log.read_bytes()
        vm.keys("alt-spc", ":editor", "ret")
        vm.expect("[EDIT] connected", 10)
        vm.expect("file=/home/river/untitled.txt", 5)
        vm.keys("ctrl-s")
        vm.expect("[EDIT] saved /home/river/untitled.txt (2 lines)", 8)
    assert checkpoint(desktop=True) == (before if args.expect_kernel_change else staged)
    print("catalog: PASS (graphical sign-in, Files and Editor document round trip)")
