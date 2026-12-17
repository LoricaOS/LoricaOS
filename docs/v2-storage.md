# Pass 14.1 · Storage foundation

This is the original baseline. See [14.1B · Volume management](v2-volumes.md)
for the subsequent writable mounts, USB and desktop candidate, then
[14.1C](v2-journal.md) for journal recovery, ext3/ext4 and exFAT data volumes.

**Local development candidate, not a release.** The Aegis change and
LoricaOS media must travel together. The distribution pin is still
`2.0.0`; these tests used a locally built ELF, not a published Aegis
2.0.0 artifact. Do not replace the pin or checksum lock with these hashes.

## What's usable

- **Fresh installs:** 4 KiB ext2, 32,768 blocks per group, up to 16,384
  groups (2 TiB). The [builder](../tools/build-rootfs.sh) reserves the
  descriptor space up front. [Setup](../user/lib/libinstall/ext2_grow.c)
  validates the single-group template, consumes reserved blocks, updates
  resize inode 7 and writes every sparse backup. It does not shift
  existing user data or grow an installed system in place. The wizard
  reports progress during inode-table initialization.
- **Files:** 64-bit seek, read, write, positioned I/O and append. Sparse
  files can cross the triple-indirect boundary. Truncation on open and
  last unlink release data and pointer blocks. The 1 TiB test is a
  logical offset, not a 1 TiB dense transfer. This does not remove limits
  in individual applications.
- **Volumes:** a writable root plus independent read-only ext2 mounts.
  An authorized caller can request `MS_RDONLY` on a clean registered
  device under `/mnt`. The mount requires `MOUNT` write and `DISK_ADMIN`
  read; disk authority is checked again on use. No app or shell received
  new privileges. Active handles pin the mount, and a physical drive
  claim prevents raw writes and GPT rescans while mounted. This is not
  general desktop automount, hotplug or safe physical ejection.
- **Recovery:** [offline checks](../user/lib/libinstall/ext2_repair.c)
  traverse all three levels of indirection, validate descriptor placement,
  detect duplicate block ownership, restore missing allocation bits and
  rebuild counters. They do not reclaim arbitrary leaks, repair every
  directory or replace `e2fsck`. At 2 TiB, tracking block ownership alone
  costs 64 MiB. Keep backups. Standalone recovery still has the
  [authentication limitation](installation.md#updates-and-recovery).

## What passed locally

The x86-64 QEMU tests used disposable drives. Both profiles were
reassembled from the previous Pass 13 **live** payloads on newly formatted
ext2 roots with a fresh console installer, graphical installer, vendored
Glyph, Recovery, local kernel identity, factory snapshot, EFI slots and
boot hashes. This was not a clean Linux distribution build. A first
desktop experiment using an old prebuilt Glyph spoke protocol 1 and was
rejected by Lumen; the source rebuild used protocol 2.

| Check | Observed result |
| --- | --- |
| `bash tools/test-ext2-grow.sh` | Partial and full groups, 16 and 17 GiB, insufficient reserve refused without changing the original prefix, 3 TiB sparse target capped at 2 TiB, payload intact and `e2fsck -fn` clean. The maximum case uses 32 inodes/group rather than 1,408. |
| `bash tools/test-ext2-repair.sh` | Missing inode and block bits, dirty state, triple-indirect block and damaged group 135 counter repaired. ext3/ext4 refused without writes. |
| Aegis `python3 test/ext2_filesize_test.py --images --large-image` | UBSan host runs with 136 groups on each of 1, 2 and 4 KiB block sizes, plus 16,384 groups on a sparse 2 TiB disk. Allocated in the last group, wrote across 1 TiB, reopened, truncated and unlinked with forced checks between processes. Tested disk-full rollback, failed eviction and writeback retry, duplicate handles and authority checks. |
| Aegis `gmake test` and `gmake -f Makefile.arm64 test` | 45 guest checks per architecture including 64-bit sparse I/O and a 600-entry directory. FAT and null root variants linked on x86-64; Pi 5 native image built with `aarch64-elf` tools. These three variants were not boot-tested. |
| Server `--large-disk` | VirtIO, 17 GiB, 4,454,139 filesystem blocks after GPT and EFI overhead. Forced check, disk-only UEFI boot and new account sign-in passed. |
| Server `--encrypted --nvme4k` | 192 MiB, 4 KiB native NVMe sectors, installed unlock and sign-in passed. |
| Desktop `--desktop --lifecycle --settings --documents` | Cancellation preserved both disks. After install, sign-in, settings, file replacement, unlink, forced checks, password change and second cold boot passed. |
| Separate volume probe | Test-only init on a RAM root mounted sparse 2 TiB VirtIO and 17 GiB NVMe volumes together, checked distinct IDs, mount totals and marker contents, rejected writes, rescan and busy detach, then detached both. |
| Separate Recovery probe | Marked a fresh 17 GiB installation dirty and damaged group 130's free-block counter. The candidate recovery image booted separately, repaired one counter, and the partition copy passed `e2fsck -fn` and a second read-only check. |

For repeatable Setup tests see [installation](installation.md#repeatable-tests).
The extra two probes used disposable local fixtures, not production policy.
The host installer, boot integrity, media and release fixture tests also
passed. The latter uses test fixtures, not a signed production catalog.
The Aegis filesystem regression fixture ran with `--no-sanitize`; the
separate real-image suite used UBSan. The existing linker warning about
an RWX load segment remains.

### Matched performance check

Three alternating `perfbench_fs` runs per kernel on the same QEMU `pc`
machine, two vCPUs, 1 GiB RAM and a 128 MiB VirtIO snapshot. Each wrote
and read 32 MiB in 64 KiB calls and verified the bytes. The reported
write pass includes ext2 writeback, not a power-loss durability test.

| Metric | Pass 13 local control | Storage candidate |
| --- | ---: | ---: |
| Median write time | 847,076 µs | 425,914 µs |
| Device reads during write | 8,715 | 514 |
| Device writes during write | 8,718 | 8,718 |
| Median read time | 295,642 µs | 299,431 µs |

Newly allocated blocks no longer require a read before zeroing. This
roughly halved the measured write time. There was no measured read gain.
These are VM results, not a hardware throughput claim.

### Local identity

The local artifacts are in `build/v2/storage/candidate/`; checks are in
`build/v2/storage/checks/` and Aegis `build/pass14-storage/`.

| Input or artifact | SHA-256 |
| --- | --- |
| Pass 13 control kernel | `1ce4eb7e2ae8e96f9c606218838558055dfe2d2dfa138ebc4a79ed2d29020ca8` |
| Candidate kernel | `b0baa2aa6f7efc7dc5ae9f9032a3c548b687228a6d7176cad5f9c8b5c8f882b8` |
| Desktop ISO | `baf5720f402037f16af0a2cb14a72f4fb49b00af38be831e8bcd1decd8ab20f6` |
| Server ISO | `ba46697f900ff9362d1d74b318910513197f456c44ed14d5c37b71e041eed004` |

## Remaining gates

Do not enable ext3/ext4 by loosening the feature masks. They require a
tested journal, ordered commit and replay, extent and checksum support,
and explicit interoperability and power-cut qualification. Other follow-ups
are writable secondary volumes, multiple partitions on one drive, media
identity and ejection, Files and Disk Utility integration, larger encrypted
install tests and real hardware. NVMe, AHCI and negotiated VirtIO flushes
are implemented; not every storage transport has a flush callback.
The earlier 600-second soak was not rerun on this candidate.

Rollback for development means returning to the previous **matched** media
and a separate compatible disk. Do not boot an older kernel against a new
multi-block root or a disk with large files. Preserve the original disk or
restore a verified backup; Setup is not an in-place downgrade tool.
