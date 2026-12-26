#!/usr/bin/env python3
"""Exercise Disk Utility, Files and Editor on disposable media only."""
import argparse
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time
import uuid
import zlib

from qemu_guest import qemu

MIB = 1 << 20


def run(*command):
    subprocess.run(command, check=True, timeout=60)


def seed_recovery(root, image):
    """Leave a checksummed transaction for the guest, not the host, to apply."""
    (root/'before').write_bytes(b'old')
    (root/'after').write_bytes(b'new'.ljust(4096, b'\0'))

    def edit(commands):
        subprocess.run(['debugfs', '-w', image], input=commands.encode(), cwd=root,
                       check=True, timeout=30)

    edit('write before /marker\n')
    block = int(subprocess.check_output(['debugfs', '-R', 'bmap /marker 0', image]))
    edit(f'journal_open -c -v 3\njournal_write -b {block} after\njournal_close\n')
    with image.open('rb') as f:
        f.seek(1024+96)
        if not f.read(1)[0] & 4:
            raise RuntimeError('debugfs did not publish a pending transaction')
        f.seek(block*4096)
        if f.read(3) != b'old':
            raise RuntimeError('transaction already checkpointed before boot')


def layout(root, first, second, recovery):
    """Two data partitions on one disk, never an Aegis boot candidate."""
    ext, fat = root / 'ext', root / 'fat'
    run('mke2fs', '-q', '-F', '-t', first, '-b', '4096', ext, '64M')
    if recovery:
        # The optional replacement USB device must still be a clean image.
        shutil.copyfile(ext,root/'replacement')
        seed_recovery(root,ext)
    with fat.open('wb') as f:
        f.truncate(64*MIB)
    if second=='exfat':
        run('mkfs.exfat',fat)
    else:
        run('mformat', '-i', fat, '-F', '-v', 'ARCHIVE', '::')
    entries = bytearray(16384)
    last = 130*MIB//512-1
    guid = uuid.uuid4().bytes_le
    with (root / 'data.raw').open('wb') as f:
        f.truncate(130*MIB)
        mbr = bytearray(512)
        mbr[450] = 0xee
        struct.pack_into('<II', mbr, 454, 1, last)
        mbr[510:] = b'\x55\xaa'
        f.write(mbr)
        for index, (source, kind) in enumerate((
                (ext, '0fc63daf-8483-4772-8e79-3d69d8477de4'),
                (fat, 'ebd0a0a2-b9e5-4433-87c0-68b6b72699c7'))):
            start = (1+index*64)*2048
            struct.pack_into('<16s16sQQ', entries, index*128,
                             uuid.UUID(kind).bytes_le, uuid.uuid4().bytes_le, start, start+64*2048-1)
            f.seek(start*512)
            with source.open('rb') as part:
                shutil.copyfileobj(part, f)
        for own, alternate, table in ((1,last,2), (last,1,last-32)):
            hdr = bytearray(struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 65536, 92, 0, 0,
                                       own, alternate, 34, last-33, guid, table, 128, 128,
                                       zlib.crc32(entries)))
            struct.pack_into('<I', hdr, 16, zlib.crc32(hdr))
            f.seek(512*own)
            f.write(hdr)
            f.seek(512*table)
            f.write(entries)


def workflow(vm, drive, captures, first, second, recovery):
    def shot(name):
        if captures:
            time.sleep(.4)
            vm.command('screendump capture.ppm')
            shutil.copyfile(vm.log.parent/'capture.ppm', captures/(name+'.ppm'))

    def utility():
        vm.keys('g')
        vm.expect('[DISKS] ready=0', 10)
        vm.keys(':administrator', 'ret')
        vm.expect('[DISKS] ready=1', 15)
        time.sleep(.4)

    def action(key, number, device, confirm=False):
        vm.keys(key)
        if confirm:
            vm.keys('tab', 'ret')
        vm.expect(f'[DISKS] action={number} device={device} result=0', 10)
        time.sleep(.3)

    vm.expect('[DOCK] ready')
    vm.keys('esc', 'alt-spc', ':files', 'ret')
    vm.expect('[FILES] connected', 12)
    time.sleep(.5)
    utility()
    shot('devices')
    vm.keys('down')
    if recovery:
        vm.keys('m')
        vm.expect(f'[DISKS] action=5 device={drive}d1 result=-1 error=117', 10)
        shot('pending')
        vm.keys('w')
        shot('confirm')
        vm.keys('esc')
        vm.keys('t','c')
        vm.expect(f'[DISKS] check=probe device={drive}d1 result=-1 error=117',10)
        shot('tools-pending')
        vm.keys('j')
        shot('replay-confirm')
        vm.keys('esc','c')
        vm.expect(f'[DISKS] check=probe device={drive}d1 result=-1 error=117',10)
        vm.keys('j','tab','ret')
        kind=3 if first=='ext4' else 2
        vm.expect(f'[DISKS] check=replay device={drive}d1 result={kind} error=0',30)
        shot('recovered')
        vm.keys('o')
        action('m',5,drive+'d1')
        action('u',7,drive+'d1')
    else:
        action('m', 5, drive+'d1')
        action('u', 7, drive+'d1')
    action('w', 6, drive+'d1', True)
    shot(first)
    vm.keys('down')
    vm.keys('t','c')
    kind=4 if second=='exfat' else 1
    vm.expect(f'[DISKS] check=probe device={drive}d2 result={kind} error=0',10)
    vm.keys('o')
    action('w', 6, drive+'d2', True)
    shot(second)
    vm.keys('esc')
    time.sleep(.5)
    vm.keys('v')
    vm.expect('[FILES] volumes cwd=/mnt count=2', 8)
    shot('files')
    for i, label in enumerate(('one', 'two'), 1):
        folder = '/mnt/'+drive+'d'+str(i)
        vm.keys('ret')
        vm.expect(f'[FILES] volumes cwd={folder} ', 5)
        vm.keys('ctrl-e', ':report', 'dot', ':txt', 'ret')
        vm.expect(f'file={folder}/report.txt', 10)
        time.sleep(.5)
        vm.keys(':'+label, 'ctrl-s')
        vm.expect(f'[EDIT] saved {folder}/report.txt', 8)
        vm.keys('esc')
        vm.expect('[EDIT] exit', 6)
        time.sleep(.4)
        vm.keys('backspace')
        vm.expect('[FILES] volumes cwd=/mnt count=2', 5)
        if i==1:
            vm.keys('down')
    utility()
    vm.keys('down')
    action('u', 7, drive+'d1')
    vm.keys('down')
    action('u', 7, drive+'d2')
    if drive=='usb0':
        vm.keys('up','up')
        action('e', 8, drive, True)
        shot('ejected')
        # Replace the original disk, then pull the replacement under a
        # read-only mount. It must need explicit acknowledgement, not flush
        # dirty buffers onto whatever appears next on the same USB port.
        vm.command('device_del stick')
        time.sleep(1)
        vm.command('device_add usb-storage,drive=replacement,bus=xhci.0,id=second')
        vm.expect('[XHCI] usb-storage usb0', 10)
        vm.keys('r')
        vm.expect('[DISKS] devices=1', 6)
        action('m', 5, drive)
        vm.command('device_del second')
        time.sleep(1)
        vm.keys('r')
        vm.expect('[DISKS] devices=1', 6)
        shot('unplugged')
        action('u', 7, drive, True)
    vm.keys('esc')
    time.sleep(.5)
    vm.keys('v')
    vm.expect('[FILES] volumes cwd=/mnt count=0', 5)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('iso', type=Path)
    parser.add_argument('--usb', action='store_true')
    parser.add_argument('--first', choices=('ext2','ext3','ext4'),default='ext2')
    parser.add_argument('--second',choices=('fat32','exfat'),default='fat32')
    parser.add_argument('--recovery',action='store_true',
                        help='leave an ext3/4 journal for Disk Utility to recover')
    parser.add_argument('--captures', type=Path)
    args = parser.parse_args()
    if args.recovery and args.first=='ext2':
        parser.error('--recovery requires --first ext3 or --first ext4')
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='volumes-') as tmp:
        root = Path(tmp)
        layout(root,args.first,args.second,args.recovery)
        options = ['-cdrom', str(args.iso.resolve()), '-boot', 'order=d',
                   '-drive', 'if=none,id=data,format=raw,file=data.raw']
        if args.usb:
            replacement='replacement' if args.recovery else 'ext'
            options += ['-device','qemu-xhci,id=xhci','-device','usb-storage,drive=data,bus=xhci.0,id=stick',
                        '-drive',f'if=none,id=replacement,format=raw,file={replacement}']
        else:
            options += ['-device','virtio-blk-pci,drive=data']
        with qemu(root, 'volumes', options) as vm:
            try:
                workflow(vm, 'usb0' if args.usb else 'vblk0', args.captures,
                         args.first, args.second, args.recovery)
            except Exception:
                if args.captures:
                    vm.command('screendump failure.ppm')
                    shutil.copyfile(root/'failure.ppm', args.captures/'failure.ppm')
                raise
            finally:
                if args.captures:
                    shutil.copyfile(vm.log,args.captures/'serial.log')
        with (root/'data.raw').open('rb') as f:
            f.seek(MIB)
            for name in ('ext','fat'):
                with (root/name).open('wb') as part:
                    for _ in range(64):
                        part.write(f.read(MIB))
        run('e2fsck', '-fn', root/'ext')
        if args.recovery:
            marker=subprocess.check_output(['debugfs','-R','cat /marker',root/'ext'])
            if marker!=b'new':
                raise RuntimeError('journal marker not recovered')
            print('Read-only refusal, cancel and confirmed guest journal recovery PASS')
        run('debugfs', '-R', 'dump /report.txt '+str(root/'one'), root/'ext')
        if args.second=='exfat':
            run('fsck.exfat','-n',root/'fat')
            # Locate the stream independently in the small, fresh fixture.
            data=(root/'fat').read_bytes()
            heap, _, cluster = struct.unpack_from('<III',data,88)
            def start(c):
                return (heap+((c-2)<<data[109]))*512
            base=start(cluster)
            for k in range(base,base+(512<<data[109]),32):
                if data[k]!=0x85 or data[k+32]!=0xc0:
                    continue
                name=data[k+66:k+66+2*data[k+35]].decode('utf-16le')
                if name=='report.txt':
                    c, length=struct.unpack_from('<IQ',data,k+52)
                    (root/'two').write_bytes(data[start(c):start(c)+length])
                    break
        else:
            run(shutil.which('fsck.fat') or 'fsck_msdos', '-n', root/'fat')
            run('mcopy', '-i', root/'fat', '::/report.txt', root/'two')
        for name in ('one','two'):
            if (root/name).read_bytes().rstrip(b'\n') != name.encode():
                raise RuntimeError('unexpected file contents on '+name)
        print(f'Disk Utility → Files → Editor: independent {args.first}/{args.second} documents and offline checks PASS')


if __name__ == '__main__':
    main()
