# Pass 14.1B · Volume management

**Local development media, not a distribution update.** This builds on
[14.1](v2-storage.md). Use the matching local kernel and desktop. The
published package lock, kernel pin and release checksums have not changed.
For the subsequent journal-aware desktop and supported ext3, ext4 and
exFAT subsets, see [14.1C · Journaling and modern data volumes](v2-journal.md).
For the current Tools and Health panels, USB layout restrictions and
multiple-drive behavior, see [14.1E · Disk Utility](v2-disk-utility.md).

## Use the desktop

1. Open **Files → Disk Utility** (`G` in Files) and authorize the tool
   with the administrator password. Select a drive or its indented partition.
   Use **Refresh devices** after connecting a drive, then **Scan partitions**
   on an idle drive if its GPT has not been scanned.
2. Choose **Mount read-only** first. For writes, unmount and explicitly
   confirm **Mount writable**. A working cache flush is required. This is
   for existing, clean ext2 or FAT32 data volumes; it does not format,
   repair, resize or unlock disks.
3. In Files, choose **Volumes** (`V`). Each entry shows its access mode.
   Open the volume, then work with folders or text documents as usual.
   Files and Editor have the new `VOLUME` capability, **not** `DISK_ADMIN`
   or `MOUNT`. Publication is scoped to the initiating UID and lasts until
   unmount, not just until the utility closes. Other applications, including
   the terminal, are not automatically granted access. Aegis GPT system
   partitions and the decrypted boot device cannot be published.
4. Save documents and close their windows. **Unmount** each partition, then
   choose its parent USB drive and confirm **Eject**. Wait for success.
   A busy or failed unmount is not permission to pull the drive. On a
   surprise removal, close stale handles, refresh and **Forget disconnected
   volume** only if you accept losing pending writes. Check a copy offline.
   Replug if the new drive arrived before the old mount was forgotten.

Keyboard: arrows select devices, `R` refreshes, `S` scans, `M` mounts
read-only, `W` requests writes, `U` unmounts and `E` requests ejection.
Confirmations start on Cancel. Use Tab and Return to confirm, Esc to cancel.

## Integration

- [Disk Utility](../user/bin/disk-utility/main.c) is image-managed like
  Setup but remains installed. [Login](auth-admin-migration.md) supplies the
  original account UID before switching principal. Only the fixed executable
  is allowlisted. The program checks live rights before acting, and passes
  the selected registration generation to the kernel. A generation is not a
  hardware serial number. Never select a replacement just by its reused name.
- [The client patch](v2-volume-clients.patch) targets the separately
  packaged Files and Editor sources after the earlier v2 handoffs. Replay
  with `python3 tools/stage-v2-apps.py NEW_DIRECTORY --archives ARCHIVE_DIR`
  against [the pinned source archives](../tools/v2-apps.list). Build the
  resulting clients with the matching v2 SDK for a coordinated candidate.
  The patch is **not** applied to downloaded release binaries. A normal
  build against older published inputs does not exercise this workflow.
- Kernel interface: `522` lists media, ejects or scans; `165` mounts,
  `166` detaches. `/proc/volumes` adds generation and access mode without
  changing `/proc/mounts`. GPT `pN` remains reserved for Aegis partitions;
  `dN` uses the original GPT slot for Linux filesystem and basic-data GUIDs.
  Neither EFI partitions nor unknown types are exposed as data volumes.

## Reproduce on disposable media

Use Python 3, QEMU x86-64, e2fsprogs, mtools and `fsck.fat` or
`fsck_msdos`. No real disks or network are passed to the VM.

```sh
cd /path/to/LoricaOS
iso=build/v2/volumes/candidate/desktop.iso
python3 tools/test-volumes.py "$iso"
python3 tools/test-volumes.py "$iso" --usb --captures build/volume-captures
```

The [test](../tools/test-volumes.py) constructs a 130 MiB GPT disk with
two 64 MiB data partitions. It uses the normal live password and graphical
authorization path, not a test policy. It mounts ext2 read-only, detaches,
then mounts ext2 and FAT32 writable together. Files opens both; Editor
saves different `report.txt` contents. After both unmount, the USB case
additionally ejects, substitutes a second drive on the controller, mounts
it read-only, simulates surprise removal and acknowledges the lost mount.
The harness extracts both original partitions after QEMU stops, runs
independent filesystem checks and compares the documents with expected text.

## Local evidence

Both VirtIO and xHCI runs passed with the desktop below. `e2fsck -fn`
and `fsck_msdos -n` returned success, and `debugfs` and `mcopy` retrieved
the expected independent documents. The USB test caught two issues during
development: a latched initial connect blocked GPT access, and issuing
Disable Slot inside the event loop consumed the next hotplug event.
The passing build acknowledges the initial connection and defers slot
cleanup until after the ring drains.

On the same kernel and ISO pair, `tools/test-installer.py` passed:

- Server `--large-disk`: 17 GiB VirtIO, 4,454,139 filesystem blocks,
  forced offline check, disk-only UEFI boot and sign-in.
- Server `--encrypted --nvme4k`: native 4 KiB NVMe, unlock and sign-in.
- Desktop `--desktop --lifecycle --documents`: cancellation, preservation
  of the non-target disk, login change, document replacement and deletion,
  exact file contents after a second cold boot. The removable-volume tests
  were run on the live desktop, not during this installed-session test.

The Aegis host suite `python3 test/ext2_filesize_test.py --images --volumes
--large-image` used UBSan, four pthread writers on sibling ext2/FAT32
views, injected barrier failure, stale identity checks and a cold reopen.
It also retained the separate 2 TiB sparse ext2 test. `fs_security_test.py
--no-sanitize` covered GPT overlap refusal, 4Kn read-modify-write and
encrypted parent claims. Both kernel QEMU architectures passed 45 checks;
the actual volume UI workflow was x86-64 only. FAT and null root builds
linked; the Pi 5 native image built but was not booted. The capability
authority fixture timed out with the host's default sanitizer combination;
it passed with `SANITIZERS=undefined`.

Images were reassembled locally from the previous live payloads with a
rebuilt kernel, login, installers, Disk Utility, staged Files and client
policies. This was not a fresh, signed distribution build. Local artifacts
live in `build/v2/volumes/candidate/`; logs and screenshots are under
`build/v2/volumes/`. Verify with `sha256sum -c SHA256SUMS` in the candidate
directory.

| Artifact | SHA-256 |
| --- | --- |
| Kernel | `a6161d0d59a12e00b41fb5682c374bca2f8f155e00856f477f703ea2769a1119` |
| Desktop ISO | `a312879d4a135c10089853b0f4516fc2ab3a8d2d2a5abd235fc62315df584fca` |
| Server ISO | `198e66e9185d6942278ace4b3addd192cf294356f86ee87d963352f73121efbe` |

## Limits

Use backups and disposable media. No physical USB or power-cut qualification,
automount, multi-stick transport, MBR partitions, UAS, exFAT, journal replay
or ext4. FAT32 data mounts use 512-byte logical sectors, ASCII long names
and short-name fallback; open FAT entries must close before rename/delete.
Free space is a hint. Moving directories between parents, full metadata,
ACLs, indexed ext2 directories and executing from removable volumes are not
supported. Only one xHCI mass-storage slot is available, and an uncooperative
device can refuse flush or eject. A saved document may no longer have an
open descriptor; close editors before changing media. Disk Utility does
not silently retry a failed action against a new device.
