# Pass 14.1C · Journaling and modern data volumes

For the subsequent opt-in system journal and wider data-volume support,
see [14.1D · Experimental journaled root](v2-journal-root.md).

**Local development media. Use disposable drives or copies.** This extends
[14.1B](v2-volumes.md) without changing the boot filesystem, installer,
offline root repair, capabilities, release pins or package lock. The images
reuse the previous staged desktop and server payloads, with the new local
Aegis kernel and rebuilt Disk Utility and login. They are not signed
distribution builds.

## Using a data volume

Open **Files → Disk Utility**, authorize, and select the data partition.
Start with **Mount read-only**. The kernel identifies the filesystem under
the existing media-generation claim. No raw disk grant is given to Files
or Editor. A pending ext journal is refused read-only (`EUCLEAN`, 117);
it is never silently replayed. For a disposable copy, **Mount writable**
can replay the journal before publication. The dialog defaults to Cancel.
If replay is unsupported or fails, check a copy offline with the filesystem's
native tools. Do not retry it as ext2. This is not a general repair utility.

Browse **Files → Volumes**. Save and close documents, unmount each partition,
then eject a removable drive. Wait for successful ejection. A failed flush or
unmount does not mean a drive is safe to remove.

| Data format | This candidate | Important boundaries |
| --- | --- | --- |
| ext2, FAT32 | Existing read/write paths | Not journaled |
| ext3 | Classic mapping with an internal checksummed JBD journal | One bounded transaction; no external journal or orphan cleanup |
| ext4 | Extent reads, CRC32C metadata, 32/64-byte descriptors and flex groups. Journal-aware writes on supported layouts | Low 32-bit block addresses; writes require initialized inode-resident leaves (up to four runs). Lazy allocation maps are skipped. No tree splits or indexed directories |
| exFAT | 64-bit stream and valid lengths, bitmap allocation, file replacement and directory operations | Clean single-FAT volumes, 512-byte sectors, contiguous system files, ASCII names. Growth needs contiguous space; no directory expansion or journaling |

The ext writer journals **data and metadata** together. One operation or
VFS write chunk, not an application's entire save, is the transaction.
The 48-block overlay includes evictions; home blocks cannot be written
until the commit barrier succeeds. A failed commit invalidates cached
state. Recovery supports a single checksummed descriptor at log block 1,
not general Linux journal histories, fast commits or revocations. Use an
offline checker for other layouts. See `docs/storage.md` in Aegis for the
full contract and limits. Nothing here makes ext2 or exFAT crash-atomic.

## Reproduce

Use Python 3.11+, QEMU x86-64, e2fsprogs with `debugfs journal_write`,
mtools, `fsck.fat` or `fsck_msdos`, `mkfs.exfat` and `fsck.exfat` on
`PATH`. The exFAT checks used relan/exfat 1.4.0 built as local host tools
only, not linked into Aegis. The tests operate on regular files.

```sh
# LoricaOS
iso=build/v2/journal/candidate/desktop.iso
python3 tools/test-volumes.py "$iso"
python3 tools/test-volumes.py "$iso" --first ext4 --second exfat --recovery --captures build/v2/journal/recovery
python3 tools/test-volumes.py "$iso" --first ext3 --second exfat --usb --captures build/v2/journal/usb

# Aegis
python3 test/ext2_filesize_test.py --images --volumes --journal --exfat --large-image
python3 test/ext2_parent_type_test.py
python3 test/fs_security_test.py --no-sanitize
SANITIZERS=undefined python3 test/cap_authority_test.py
```

## Local evidence

- The VirtIO ext4 test staged an uncheckpointed `debugfs` transaction.
  Disk Utility refused read-only access, displayed the writable warning,
  accepted cancellation and then recovered on explicit confirmation.
  The offline marker changed from `old` to `new`. Both ext4/exFAT and the
  ext2/FAT32 control saved distinct Editor documents through Files.
- The USB ext3/exFAT pair passed read-only and writable mounting of ext3,
  simultaneous writable mounts, both saves, detach, eject, replacement,
  surprise removal and explicit forget. All three pairs passed independent
  offline checks and exact payload comparison.
- Aegis UBSan image tests: ext3 and ext4 each passed **29** interrupted
  replacements, **13** interruptions during recovery and **27** injected
  write/barrier failures. A 17-block write crossing the cache capacity
  added **61** ext3 and **59** ext4 cuts. Only old or new contents were
  observed. `e2fsck` replayed Aegis records, including escaped data;
  Aegis replayed independently generated `debugfs` records. Corrupted
  descriptors and payloads were refused without writes.
- Tests also covered 1/2/4 KiB blocks, a checksummed external extent tree
  with holes, 1 GiB ext4 with lazy groups, cross-group ext3 inode allocation,
  FAT32/ext2 concurrent writers and a sparse 2 TiB ext2 regression. The
  exFAT test appended above 4 GiB to a preallocated stream on a sparse
  5 GiB host image, checked bytes after reopening, and ran `fsck.exfat -n`.
  This is not a sustained 4 GiB transfer.
- Both Aegis QEMU suites passed 45 checks. FAT and null root builds linked.
  Pi 5 native built using an `aarch64-elf-objcopy` alias for the image
  generator's Linux-prefixed tool name; it was not booted. The linker
  still warned about RWX load segments. The graphical workflows ran on
  x86-64 only.
- The separate filesystem suite passed with `--no-sanitize` and with
  an in-memory substitution of UBSan-only compiler flags. The default
  ASan+UBSan run timed out in `ramfs`, as did an isolated `ext2` attempt.
  A standalone hello-world also timed out with that sanitizer combination
  on this host. There is no passing AddressSanitizer result.
- `tools/test-installer.py` passed desktop `--desktop --lifecycle --documents`
  (including cancellation, untouched non-target disk and exact bytes after
  a second boot), server `--encrypted --nvme4k` and server `--large-disk`
  (17 GiB VirtIO). These are ext2 root regressions. Authentication migration,
  package, installation-media and release fixtures passed.

The interruption harness stops after individual **completed block requests
or flushes** and starts a new process. This establishes neither torn-sector
recovery nor behavior under reordered writes, dishonest barriers, real USB
controllers or physical power loss. No full graphical soak was run.

## Local artifacts

`build/v2/journal/candidate/` contains the matching pair and kernel
`local-c6a62a1c908120b8`. Run `sha256sum -c SHA256SUMS` there. Logs and
captures are under `build/v2/journal/`; Aegis logs are in `build/pass14c/`.

| Artifact | SHA-256 |
| --- | --- |
| Kernel | `c6a62a1c908120b86f53ad780b6a6c315f583cf03b0122a9fe1281aa93293097` |
| Desktop ISO | `fb3460e1013b99d1d6b91a7d7d4d844c790eeb250dd3073b88a7170650ada564` |
| Server ISO | `5cc2e084ad9c8c708445a0c524d70fbfb63ffc98e1e8ab67ee39105021c43c38` |
