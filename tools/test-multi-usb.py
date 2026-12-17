#!/usr/bin/env python3
"""Exercise simultaneous xHCI disks and same-port replacements on a live desktop ISO.

Requires qemu-system-x86_64 and e2fsprogs on PATH. All writable media are
temporary whole-disk ext2 images; no host block device is accepted.
"""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from qemu_guest import qemu


def stick(name, port):
    return f'usb-storage,drive={name},bus=xhci.0,port={port},id=stick-{name}'


def replace(vm, old, new):
    # Force a disconnect/reconnect between guest polls. There may be only
    # one change event and the port will already read "connected" again.
    vm.command('stop')
    vm.command(f'device_del stick-{old}')
    vm.command('device_add ' + stick(new, 1))
    devices = vm.command('info usb')
    vm.command('cont')
    if f'ID: stick-{new}'.encode() not in devices or b'ID: stick-bravo' not in devices:
        raise RuntimeError(f'USB replacement failed: {devices!r}')
    vm.expect('[XHCI] usb-storage usb2 ', 12)


def workflow(vm, capture):
    def utility():
        vm.keys('g')
        vm.expect('[DISKS] ready=0', 12)
        vm.keys(':administrator', 'ret')
        vm.expect('[DISKS] ready=1', 15)
        time.sleep(.4)

    def action(key, number, drive, confirm=False):
        vm.keys(key)
        if confirm:
            vm.keys('tab', 'ret')
        vm.expect(f'[DISKS] action={number} device={drive} result=0 error=0', 12)
        time.sleep(.3)

    def write_first(drive, text, count):
        # Return to Files, then use the normal Editor save and fsync path.
        vm.keys('esc')
        time.sleep(.5)
        vm.keys('v')
        vm.expect(f'[FILES] volumes cwd=/mnt count={count}', 8)
        vm.keys('ret')
        vm.expect(f'[FILES] volumes cwd=/mnt/{drive} ', 6)
        path = f'/mnt/{drive}/report.txt'
        vm.keys('ctrl-e', ':report', 'dot', ':txt', 'ret')
        vm.expect(f'file={path}', 12)
        time.sleep(.5)
        vm.keys(':' + text, 'ctrl-s')
        vm.expect(f'[EDIT] saved {path}', 10)
        vm.keys('esc')
        vm.expect('[EDIT] exit', 6)
        time.sleep(.4)
        vm.keys('backspace')
        vm.expect(f'[FILES] volumes cwd=/mnt count={count}', 6)

    vm.expect('[XHCI] usb-storage usb0 ')
    vm.expect('[XHCI] usb-storage usb1 ', 12)
    vm.expect('[DOCK] ready')
    vm.keys('esc', 'alt-spc', ':files', 'ret')
    vm.expect('[FILES] connected', 12)
    time.sleep(.5)
    utility()
    action('w', 6, 'usb0', True)
    vm.keys('down')
    action('w', 6, 'usb1', True)
    capture('both-writable')
    write_first('usb0', 'alpha', 2)

    # Cleanly commit alpha, then pull it under a read-only mount. Its
    # reservation must survive even if the hardware slot gets reused.
    utility()
    action('u', 7, 'usb0')
    action('m', 5, 'usb0')
    replace(vm, 'alpha', 'charlie')
    vm.keys('r')
    vm.expect('[DISKS] devices=3', 8)
    capture('pinned-and-replaced')
    vm.keys('down', 'down')
    action('m', 5, 'usb2')
    action('u', 7, 'usb2')

    # Keep the eject confirmation open across a replacement with the same
    # name and geometry. Only the generation distinguishes the two disks.
    vm.keys('e')
    replace(vm, 'charlie', 'delta')
    vm.keys('tab', 'ret')
    vm.expect('[DISKS] action=8 device=usb2 result=-1 error=16', 10)
    time.sleep(.4)
    vm.keys('down', 'down')
    action('m', 5, 'usb2')
    action('u', 7, 'usb2')
    action('e', 8, 'usb2', True)
    capture('independent-eject')
    vm.command('device_del stick-delta')

    # The surviving drive must still be writable while usb0 is offline
    # and unacknowledged. Files should offer only the live mount.
    write_first('usb1', 'bravo', 1)
    utility()
    action('u', 7, 'usb0', True)
    vm.keys('r')
    vm.expect('[DISKS] devices=1', 8)
    action('u', 7, 'usb1')
    action('e', 8, 'usb1', True)
    vm.keys('esc')
    time.sleep(.5)
    vm.keys('v')
    vm.expect('[FILES] volumes cwd=/mnt count=0', 8)


def digest(image):
    with image.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').digest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('iso', type=Path)
    parser.add_argument('--captures', type=Path)
    args = parser.parse_args()
    if not args.iso.is_file():
        parser.error('expected a desktop ISO file')
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='multi-usb-') as tmp:
        root = Path(tmp)
        options = ['-cdrom', str(args.iso.resolve()), '-boot', 'order=d',
                   '-device', 'qemu-xhci,id=xhci']
        original = {}
        for name in ('alpha', 'bravo', 'charlie', 'delta'):
            image = root / (name + '.raw')
            subprocess.run(['mke2fs', '-q', '-F', '-t', 'ext2', '-b', '4096', image, '64M'],
                           check=True, timeout=60)
            if name in ('charlie', 'delta'):
                original[name] = digest(image)
            options += ['-drive', f'if=none,id={name},format=raw,file={image.name}']
        options += ['-device', stick('alpha', 1), '-device', stick('bravo', 2)]
        with qemu(root, 'multi-usb', options) as vm:
            def capture(name):
                if args.captures:
                    time.sleep(.4)
                    vm.command('screendump capture.ppm')
                    shutil.copyfile(root/'capture.ppm', args.captures/(name+'.ppm'))

            try:
                workflow(vm, capture)
            except Exception:
                capture('failure')
                raise
            finally:
                if args.captures:
                    shutil.copyfile(vm.log, args.captures/'serial.log')

        for name in ('alpha', 'bravo', 'charlie', 'delta'):
            image = root / (name + '.raw')
            subprocess.run(['e2fsck', '-fn', image], check=True, timeout=60)
            if name in original:
                if digest(image) != original[name]:
                    raise RuntimeError(f'read-only replacement {name} changed')
            else:
                data = subprocess.check_output(['debugfs', '-R', 'cat /report.txt', image], timeout=30)
                if data.rstrip(b'\n') != name.encode():
                    raise RuntimeError(f'unexpected report on {name}: {data!r}')
        print('Two USB disks, pinned disconnect, stale eject refusal, independent saves and offline checks PASS')


if __name__ == '__main__':
    main()
