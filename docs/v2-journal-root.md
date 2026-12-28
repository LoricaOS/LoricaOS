# Pass 14.1D · Experimental journaled root

Local, unpublished x86-64 development images. Use disposable disks and
backups. **Ext2 remains the default.** No release pins, package locks or
existing installations were changed. This continues the
[14.1C data-volume work](v2-journal.md).
For subsequent changes to journal batching, ext4 data volumes and the
encrypted sign-in investigation, see [14.1E](v2-disk-utility.md).

## Install or recover

In [Setup](installation.md) choose **Use an ext3 journal (experimental)**
on the Security page, or answer Yes to the equivalent console question.
Check the review before confirming the disk. Encryption and journaling are
independent. The installed filesystem is ext3, not ext4. The live root and
offline recovery environment still boot ext2.

1. Setup verifies and personalizes the same compact ext2 factory template
   as before. It checks journal space and a generation-checked device flush
   before the first target write.
2. After growth, Setup reserves 1,025 newly available blocks in group zero,
   builds the native 4 MiB JBD journal and indirect map, checks writeback,
   and updates allocation counts, inode 8 and sparse backups. It publishes
   the primary superblock last. Encrypted targets use the same XTS view
   throughout. Installation itself is not transactional; restart a failed
   installation from live media.
3. Aegis checks the system partition and journal profile, replays supported
   committed transactions and reclaims classic open-unlinked files before
   loading normal root policy. Normal boot does not ask before replaying
   this explicitly selected system journal.
4. The separate **LoricaOS Recovery** entry can unlock the installation
   and asks before replay. It uses the kernel's replay code with an exclusive
   generation-checked claim, not an independent userspace journal parser.
   The offline scanner accounts for the journal and rejects unsupported or
   pending layouts. There is no installed-account authentication flow in
   standalone Recovery. Do not treat this as an authenticated repair tool.

## Scope and limits

- Journal operations cover one namespace operation or VFS write chunk,
  **not** an arbitrary multi-write save. The synchronous writer uses one
  descriptor, up to 128 blocks depending on format and block size. Replay
  can cross the ring boundary and handles multiple commits, revocations
  and incomplete tails. Limits: 4,096 records, 128 surviving payloads,
  256 classic orphan entries. No fast commits, external journals, orphan
  files in use, or arbitrary Linux journal histories.
- Ext4 **data** volumes can grow from inline extents to four external
  leaves, split unwritten extents and free the resulting trees. A shallow
  indexed directory is converted to native linear layout on edit. Deeper
  mutations, initializing lazy bitmaps and an ext4 boot root remain out
  of scope. A free-space report can include skipped allocation groups.
- ExFAT data volumes use UTF-8 names and the volume's UTF-16 upcase table
  for matching and hashing. Growth can switch to FAT chains and extend
  directories. The VFS component limit remains 255 UTF-8 bytes. Single
  FAT, 512-byte sectors and consecutive system tables are still required.
  ExFAT is not journaled.

## Validation and reproduction

See `docs/storage.md` in Aegis for the disk contract. Use matching QEMU
firmware (`--code` and `--vars`), e2fsprogs including `debugfs journal_write`,
mtools and `mkfs.exfat`/`fsck.exfat`. The encrypted replay test additionally
uses Python `cryptography` for independent sector encryption and decryption.
Desktop offline journal replay is unsupported in the installer test.
Use `--desktop --journal --replay boot` on desktop. Server supports both
`--journal --replay offline` and `--journal --replay boot`.

```sh
# LoricaOS
d=build/v2/storage-d/candidate
python3 tools/test-installer.py "$d/desktop.iso" --desktop --journal --lifecycle --documents
python3 tools/test-installer.py "$d/server.iso" --encrypted --nvme4k --journal --replay boot
python3 tools/test-installer.py "$d/server.iso" --encrypted --nvme4k --journal --replay offline
python3 tools/test-installer.py "$d/server.iso" --large-disk
python3 tools/test-volumes.py "$d/desktop.iso" --first ext4 --second exfat --recovery
python3 tools/test-volumes.py "$d/desktop.iso" --first ext3 --second exfat --usb
bash tools/test-ext2-grow.sh
bash tools/test-ext2-repair.sh

# Aegis
python3 test/ext2_filesize_test.py --images --volumes --journal --exfat --large-image
python3 test/ext2_filesize_test.py --journal-bench --no-sanitize
```

The installed replay fixture stops the VM, stages a checksummed transaction
with `debugfs` and verifies that the marker is still old on disk before
boot. It then checks the new bytes and runs `e2fsck -fn` on the stopped
volume. This is independent replay evidence, not an actual power interruption.

On the local candidate, graphical Setup passed cancellation and preserved
the second disk. The installed ext3 desktop passed sign-in, replacement,
deletion and exact document checks after a second disk-only boot. The
encrypted 4Kn server passed boot-time journal replay and the default
ext2 server passed the 17 GiB growth/boot test. The desktop data-volume
workflows passed ext4/exFAT recovery on VirtIO and ext3/exFAT on USB,
including ejection, replacement and unexpected disconnection.

Encrypted offline Recovery passed the prompt, replay, independent marker
and filesystem checks on both candidate runs. The first run timed out at
the subsequent server sign-in, after unlocking and mounting `cryptroot`.
The same command on a fresh disk passed end to end on retry. The cause
is unresolved; see `checks/cryptrecover-first-timeout.log` and
`checks/candidate-cryptrecover.log`. Do not count this as a clean soak.

Both Aegis QEMU kernel suites passed 45 checks. FAT and null root builds
linked; Pi 5 native built using the local cross-objcopy alias but was not
booted. Linker warnings about RWX segments remain. The filesystem regression
fixture ran with `--no-sanitize`; image tests used UBSan. The capability,
process and descriptor fixtures passed, as did the host Setup authorization,
growth, offline repair, media, package and release fixtures. No physical
hardware, full graphical soak, signed distribution build or ASan qualification.

The UBSan image suite passed 125 ext3 root sector-prefix interruptions
with reversed writes inside flush boundaries. Ext3/ext4 data-volume tests
passed 56 replacement cuts, 118 data cuts, 26 recovery cuts and 52 injected
I/O failures. The suite also covered wrapped logs, revocations, unlinked
open files, a 256 KiB transaction, a 360-run ext4 edit, indexed-directory
conversion, Unicode and fragmented exFAT growth, and the 2 TiB ext2 test.
Tests assume atomic 512-byte sectors and honest flushes. They do not model
intra-sector tears, physical power loss, lost acknowledged writes or a
controller violating barriers.

The host microbenchmark performs 512 synchronous 4 KiB overwrites on a
file-backed ext3 root. The median of three runs went from 129.03 to 89.38
microseconds of process CPU time per operation, with 7 to 6 barriers and
68 to 61 sectors per operation. The comparison is against the pre-optimization
14.1D implementation, not ext2. Host barriers call `fflush`, not `fsync`;
these numbers do **not** measure device throughput or physical flush latency.

## Candidate

Images reuse the previous staged application payloads, with rebuilt Setup,
Recovery, Disk Utility, login and kernel. The local build directory above
contains `SHA256SUMS`; verify with `sha256sum -c SHA256SUMS` there. Logs
are under `build/v2/storage-d/checks/` and Aegis `build/pass14d/`.

| Artifact | SHA-256 |
| --- | --- |
| Kernel | `ebb77a65b3b58a6a6343bf5350c04a58e3bf6a7c39c7af3fafcf83c44623cf1c` |
| Desktop ISO | `66c4ab52c2afc6d9300f40e09badd0b91a2ae3e6986408c1949bbe602bc1547d` |
| Server ISO | `c5e87a10631a22d1cc254196bbf36baab80b36cd130caa68a6010942677b1c53` |
