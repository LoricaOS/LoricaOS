# 14.1E · Disk Utility and storage qualification

Local x86-64 development candidate, kernel `local-72250a9b5b1ec769`.
Use disposable media. The installation default is **ext2**; the
[experimental ext3 system profile](v2-journal-root.md) remains opt-in.
Use the matching Aegis kernel and desktop. No release update is implied.

## Using Disk Utility

Open **Files → Disk Utility** (`G`), authorize the window and select the
drive or indented partition. Authorization is still limited to the fixed
administrative executable. Files and Editor do not receive raw disk access.

- **Overview** (`O`): mount, unmount, rescan and eject. Use `R` to refresh
  after connecting a drive and `S` on the idle drive to scan for partitions.
  Multiple direct-attached bulk-only USB devices can coexist (`usb0`–`usb7`,
  subject to controller limits and the 16-entry registry including partitions).
  Only `usb0` is an automatic USB boot candidate. A disconnected mount can
  keep its old name reserved; close handles and forget it only if you accept
  losing pending changes. Always unmount and eject before unplugging.
- **Health** (`H`): reads `/proc/smart` for `nvme0` and its partitions.
  The warning status, temperature, spare, endurance used, hours and cycles
  belong to the controller. Unsupported drives show **unavailable**, not OK.
- **Tools** (`T`) → **Check volume** (`C`): read-only, on an idle data
  volume. Checks the supported mount metadata and root, including ext4
  allocation map consistency where supported. It does not walk every file,
  test every sector or replace the format's full offline checker.
- **Replay journal** (`J`) becomes available for a detected pending ext3/4
  journal on writable media with flush support. Back up the disk first.
  Cancel is the default; confirm to apply the log, sync and repeat the
  read-only check without publishing a mount. Do not attempt other writes
  after a failed replay. Boot the separate Recovery image for an installed
  system partition. The GUI does not unlock or repair an active root.

### Changing a USB layout

This is **not** a general partition editor. Use an idle removable drive
with 512-byte sectors, 34 MiB–2 TiB. Only the following sequence is supported:

1. Select the drive. **Create data partition** (`N`) writes a protective
   MBR and mirrored GPT with one Microsoft Basic Data partition starting
   at 1 MiB. The old MBR/GPT regions must be zero or match a verified empty
   layout. Zeroed headers are not proof the rest of the disk is empty.
2. Select the new partition. **Format as FAT32** (`F`) quick-formats it.
   Re-select the partition after the rescan and check it before mounting.
3. **Delete partition** (`D`) leaves an empty GPT. Formatting and deletion
   both require the exact single-partition layout, including both GPT
   copies, identifiers, type, attributes, geometry, label and checksums.
   Neither securely erases old data. Recreating a partition can expose
   its previous contents.

Each change requires typing the selected device name and activating the
specific confirmation button. Esc cancels. The kernel checks the **selected
generation** and holds a whole-drive claim across all reads, writes,
barriers and verification. The client rechecks the physical generation on
every transfer. A touched drive is rescanned before the claim is released.
There is no fallback to name-only writes. This prevents selection races,
not power loss. Writes are **not atomic**. Stop and inspect a copy offline
after I/O or verification failure. There is no resize or arbitrary GPT edit.

## Filesystems and performance

- Checksummed ext4 data mounts initialize lazy allocation maps, including
  flex groups. Extent mutation can split and grow a tree up to depth five;
  tests reach depth two, including a 6,900-extent libext2fs fixture.
  Checksummed half-MD4 directories support native HTree edits and splits
  through one internal level, not arbitrary large directories.
- Journaled writes batch contiguous requests and alternate two disjoint
  log windows. A successful write **still waits for the home-block flush**.
  The last data-write log can remain replayable until superseded or synced.
  This is deferred log retirement, not asynchronous checkpointing. Explicit
  sync, detach and orderly shutdown drain it. See `docs/storage.md` in Aegis.
- The file-backed benchmark (three runs, median host CPU time) went from
  91.07 to 43.10 µs per 4 KiB overwrite. For 512 operations the old run
  counted 3,072 barriers and 31,232 sectors; the new run counted 1,538
  barriers and 29,187 sectors **including final sync**. The older benchmark
  did not include a final sync. The new 32 × 64 KiB run counted 98 barriers.
  This is not a physical device latency or throughput measurement.
- GPT forwards aligned native runs directly. The host fixture checks that
  a 64 KiB encrypted write reaches a simulated 4Kn parent as **one write
  without a read**, with independent 512-byte XTS units. Partial sectors
  still preserve neighboring data via serialized read-modify-write.

**Ext4 installation decision: no.** The kernel's system-root loader
admits classic ext2 and the specific ext3 profile. Setup builds and grows
an ext2 template; the offline scanner understands classic block mappings
and a specific internal journal. A supported ext4 root needs one agreed
feature profile, a creator/grower, boot admission and replay, and a matching
offline checker for extents, allocation and checksums. Require those to
pass encrypted and plain install, interruption and recovery tests before
offering another choice. Do not pass ext4 to the ext2 repair path.

## Qualification

The combined local media are in `build/v2/storage-e/candidate/`. Checks:

- QEMU desktop ext3 install, review cancellation and untouched second disk,
  changed login, cold reboot and exact document contents; 17 GiB default
  ext2 server install; independent pending transactions on encrypted 4Kn
  NVMe, both normal boot and offline Recovery, with stopped-image checks.
- The 14.1D timeout was **not reproduced**, not conclusively fixed.
  Its log showed eight masked characters and concurrent service output,
  but no proof the guest had consumed Return. The console test now awaits
  each masked echo, observes the post-authentication clear separately from
  the shell prompt, verifies `pwd`, and saves per-boot logs with `--captures`.
  Four consecutive disk-only boots passed on a pilot and three on the
  combined candidate after encrypted offline recovery. No automatic retries
  or longer shell deadline. Candidate shell readiness: 6.62, 5.85 and 5.69 s
  from the start of password input.
- QEMU NVMe telemetry and USB create/format/mount/delete, independent GPT
  CRCs, `fsck_msdos` and mtools. With the confirmation still open, swapping
  `usb0` for a same-size device on the same port caused the create request
  to fail. Both the replacement and the separate NVMe image were unchanged.
  Two sticks retained independent documents through disconnect, replacement,
  stale eject refusal and clean eject. Explicit offline ext4 and USB ext3
  replay both passed, including cancellation, read-only remount, writes from
  Editor and independent checks of the recovered bytes and exFAT sibling.
- Host layout fixtures cover 34 MiB through sparse 2 TiB, including failures
  at 28 create, 93 format and 25 delete I/O steps and silent write damage.
  Aegis real-image tests ran under UBSan, including 298 reordered/sector
  prefix cuts, 143 other cuts and 79 injected I/O failures. These assume
  atomic 512-byte sectors and honest flushes, not physical power loss.
- Aegis guest suites: x86-64 and ARM64 each 45/45. Pi 5 native, FAT and
  null-root configurations compiled only. Host filesystem regression passed
  without sanitizers and capability authority passed with UBSan; default
  ASan runs timed out on this host. Existing RWX linker warnings remain.
  No physical device qualification.

### Reproduce

Use Python without `-O`, QEMU, matching UEFI firmware, e2fsprogs, mtools,
a FAT checker, exFAT utilities and Python `cryptography`. All writable
guest media are disposable files created by the tests.
Desktop offline journal replay is unsupported in the installer test.
Use `--desktop --journal --replay boot` on desktop. Server supports both
`--journal --replay offline` and `--journal --replay boot`.

```sh
# LoricaOS; add --code and --vars to installer tests for non-default firmware.
d=build/v2/storage-e/candidate
python3 tools/test-disk-layout.py
python3 tools/test-disk-utility.py "$d/desktop.iso"
python3 tools/test-multi-usb.py "$d/desktop.iso"
python3 tools/test-volumes.py "$d/desktop.iso" --first ext4 --second exfat --recovery
python3 tools/test-volumes.py "$d/desktop.iso" --first ext3 --second exfat --recovery --usb
python3 tools/test-installer.py "$d/desktop.iso" --journal --desktop --lifecycle --documents
python3 tools/test-installer.py "$d/server.iso" --large-disk
python3 tools/test-installer.py "$d/server.iso" --encrypted --journal --nvme4k --replay boot
python3 tools/test-installer.py "$d/server.iso" --encrypted --journal --nvme4k --replay offline --signin-boots 3

# Aegis
python3 test/ext2_filesize_test.py --images --volumes --journal --exfat --large-image
python3 test/ext2_filesize_test.py --journal-bench --no-sanitize
python3 test/fs_security_test.py --no-sanitize
```
