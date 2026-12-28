# LoricaOS Setup

This guide describes development media, not the [1.6.2 live ISOs](getting-started.md).
For the [reviewed preview](v2-release.md), use a disposable VM disk.

![Live Setup in QEMU, with encryption enabled by default](v2-release-setup.png)

## Opening the boot menu

The x86 desktop starts the sunrise automatically on both live media and
installed systems. To open Limine, start tapping **Home** while the
firmware logo is still visible. The **down arrow** also opens the menu
and moves the selection. Limine listens for a quarter of a second with
no visible countdown. Use the arrow keys and **Enter** to choose a boot
option.

Both media offer text, debug and input diagnostics without the sunrise.
Installed systems also offer the previous kernel and [standalone
recovery](#updates-and-recovery). Server boot options are unchanged.

## Installing

The desktop wizard and console `installer` are separate front ends to
`user/lib/libinstall`. Neither invokes the other. Use the current live ISO,
not an ISO with only one of the installer binaries replaced.

1. Boot the live desktop or server. Use the [live credentials](../README.md#live-session-credentials).
   Open **Install LoricaOS** with Ctrl+Alt+I. The full-screen wizard uses
   the fixed live administrator password automatically. The console
   `installer` asks you to enter it. Both wait for confirmation before
   writing to a disk. Review is step 5 in the wizard and step 3 on the console.
2. Choose a whole disk by **name and capacity**. Rescan after changes.
   In the GUI use the mouse or Up/Down. Tab moves between controls, Space
   changes switches, and Esc goes back or closes. The console accepts a
   disk number, `r` to rescan, and an empty selection to cancel.
3. Set up the primary user. Usernames start with a lowercase letter or `_`,
   continue with lowercase letters, digits, `_` or `-`, and fit in 31 bytes.
   `wheel` is reserved. Passwords are 1–63 printable ASCII characters.
   The administrative password can be separate or the same as the login.
4. Decide whether to encrypt the system partition. Encryption is on by
   default. Boot-time unlock uses the **original account password**, not
   the administrator password. There is no automatic rekey on login password
   changes. The EFI partition is not encrypted. On the [14.1D development
   images](v2-journal-root.md), **Use an ext3 journal (experimental)** is a
   separate choice, off by default. The console defaults to No. This is for
   new installations on disposable disks; it is not an upgrade or conversion.
5. Check the review, then type the exact disk name. In the wizard, click
   **Erase and install**, or press Enter to focus it and Enter again to
   commit. On the console, submitting the matching name commits. Do not
   power off during setup. A failure after writing starts can leave an
   incomplete disk. Keep the live media attached and address the reported
   error. Choose **Start over** or run `installer` again to rescan disks and
   reenter your details. Setup cannot roll back a partial installation.
6. After success, remove the ISO, boot the disk in UEFI mode and sign in
   with the username shown on the completion screen. BIOS can boot
   the live ISO, but the installed disk requires UEFI. The desktop starts
   at the greeter and the server at text login.

The live desktop plays *The Far Shore* on repeat while Setup is open.
Click the top-right music control to mute or resume. You can also press
**M** on the welcome, disk, installation and completion screens. Setup
works without audio hardware. Closing the wizard stops playback.

The sunrise and progress bar follow the bytes Setup has written and
verified for the system, optional encryption header and UEFI image.
They can pause during preparation or filesystem growth. The last 1%
waits for a successful final disk flush.

Back up existing data first. Repartitioning is **not secure erasure**. No
partition is preserved. Setup creates a protective MBR, primary and backup
GPT, an 8 MiB EFI partition at 1 MiB, then an ext2 system partition by
default. The experimental ext3 option adds a 4 MiB internal journal plus
one 4 KiB indirect block. It requires a matching kernel and working flush.
With the [Pass 14 storage candidate](v2-storage.md), the filesystem grows
to the available space up to **2 TiB**. A short final group that cannot
hold its own metadata is omitted. Excess space is not made available as
another partition. This is for **new installations only**. Older installers
and kernels have a 16 GiB limit; do not boot them on a larger root.

## After installation

On the [development desktop](v2-volumes.md), open **Files → Disk
Utility** to mount a data drive. Start with read-only access. The
[14.1C candidate](v2-journal.md) added ext3/ext4 and exFAT data
support. A confirmed writable mount can replay a
pending journal. Use disposable media during qualification. To disconnect
USB storage, close open documents, unmount each partition, select the
parent drive and choose **Eject**. Wait for confirmation.

The three prompts can start with the same password but are independent:

| Prompt | How to change it |
| --- | --- |
| Bastion or text login | Run `adminpw --login river`, substituting the installed username. |
| Administrator approval | Run `adminpw` with no arguments. |
| Encrypted disk at boot | Keep the **original** Setup account password. Neither command rekeys the disk. |

Both commands require administrator approval and prompt twice for the new
password. For a login, use 1–63 printable ASCII characters. This is an
administrator reset, not an unprivileged self-service command. It supports
accounts created by Setup and `useradd`; it does not unlock disabled
accounts or convert other password formats. Do not edit accounts concurrently.

## Updates and recovery

Back up your home directory before updating. On an installed system with
the protected [Herald state](../README.md#herald-state) and a compatible
signed catalog, run `lorica-update`. Expect separate administrator prompts
for the updater and each Herald operation. Do not switch disks during an
update. If a release is already waiting for its kernel, `lorica-update`
resumes at the comparison instead of staging another release.

The local [v2 compatibility checks](v2-updates.md#a--herald-compatibility)
require a versioned release manifest matching the installed profile and
architecture. An unsupported transaction is not a request to roll back.
Keep the disk intact and use the matching version of the recovery tools;
do not delete or edit the transaction to force completion.

- A matching kernel lets the updater finalize the package changes.
- If the staged kernel differs, the updater **does not write the EFI
  partition**. Run `herald recover rollback` to restore the previous
  package state. For a new kernel, use a coordinated new image after
  backing up. Do not use `herald recover complete` to override a mismatch.
- If power was lost at the pending-kernel handoff, boot normally and use
  `herald recover rollback` to undo the pending transaction. This path
  assumes a bootable system and an intact transaction. It is not a remedy
  for interrupted installation, arbitrary filesystem damage, or a lost
  unlock password.

Limine checks the full padded kernel against its configuration, and the
EFI loaders have that configuration's hash enrolled. Copying a new ELF
alone would leave the primary entry unable to boot. The release package
does not carry replacements for the entire boot chain.

**Standalone recovery is separate.** The experimental recovery menu entry
boots a different root with its own disk policy. It has no installed-account
authentication flow. Do not depend on it as an authenticated repair path.
If several partitions appear, check the name and size, then enter the
full number from the list. Press Enter on an empty line to cancel.
For a 14.1D journaled installation, use the matching Recovery image. After
unlock, explicitly confirm replay if prompted. The offline bitmap checker
will not operate on a pending journal. If replay fails, keep the disk
offline and check a copy with external tools.
See the [authority design issue](auth-admin-migration.md#standalone-recovery)
and [catalog qualification boundaries](desktop-distribution.md).

## Source and commit boundary

`make desktop-iso`, `make desktop-dev-iso` and `make server-iso` produce
an installable second Limine module. The standalone ESP used for updates
and recovery remains exactly 8 MiB. The live ISO's `/boot/esp.img` is:

| Bytes | Contents |
| --- | --- |
| First 512 bytes | `LORINST3`, little-endian template metadata, SHA-256 and zero padding |
| Payload | One zlib stream: unchanged 8 MiB FAT ESP followed by the compact factory ext2 image |
| Last 0–511 bytes | Zero padding to the next 512-byte sector |

After the eight-byte magic come eleven 32-bit fields: the factory count of
4 KiB blocks, the `/home/live` directory-entry offset, four inode offsets
and four data offsets for passwd, shadow, group and the admin credential,
and the original live block count. All offsets are bytes relative to the
start of ext2. The digest covers the 52-byte descriptor prefix, then the
**expanded** ESP and factory root, in that order. This is an internal
consistency check, not a signature. Limine's existing module hash covers
the whole packed file. The kernel passes it to userland as `ramdisk1`.

The image builder uses `debugfs` on a copy, strips live-only files and
autologin, and uses `resize2fs` to shrink the **filesystem**, not truncate
its data. The target is the live module's stored length rounded up to MiB
plus one MiB, capped at its original logical size. It checks ext2 before
shrinking, locates the one-block account files and home **after** resizing
and runs `e2fsck -fn` on the finished template. Normal boot does not
decompress this module. Only Setup reads it, in 64 KiB chunks, directly
into its private staging copy. The
declared live geometry must match `ramdisk0` (at most 128 MiB); the
factory filesystem must fit inside that bound. Target selection still
requires room for the original live geometry. Setup checks the stream end,
expanded size, padding, digest and account layout before personalizing
or writing the disk. It does not transfer
live-session files, logs, settings, added software or live account changes.
Bare ESPs, `LORINST1` and `LORINST2` are rejected rather than falling back to `ramdisk0`.
Rebuild the live root, Setup, Recovery and both EFI kernel slots together.
New templates reserve 127 additional descriptor blocks with `mke2fs
-E resize=536870912`. Setup rejects incompatible templates before GPT
writes. An old `LORINST3` header alone is not evidence of that reserve.

Before disk writes, Setup takes a shared installer lock on the live system
and rechecks the selected name, sector format, capacity, existing root and
first two sectors. The device ABI does not supply model, serial or removable
media identity. **Do not hot-swap disks**: identical disk metadata is not a
unique hardware identity. The installer excludes ISO9660 media and only
offers disk names the pinned kernel probes at boot. It rejects a target
behind a higher-priority LoricaOS root. Disconnect other system disks when
possible; the kernel's root selection is independent of the UEFI boot order.

The installer checks GPT writes by reading them back, requires exactly the
expected 512-byte logical root device after rescan (`p1`, because Aegis
only registers its own root type), verifies the root data including the
optional encryption header, grows ext2 with checked metadata writes, adds
the optional system journal, then copies and verifies the ESP. The grow step marks its work in progress,
checks the new groups and sparse backups, then publishes the larger
geometry last. It requests cache flushes before and after publication.
Verification detects I/O failures, not loss
of power or firmware that fails to persist acknowledged writes. As before,
growing into free space does not securely erase prior disk contents.

## Repeatable tests

Run from the LoricaOS tree. The integration tests require Python 3.11+,
QEMU x86-64, e2fsprogs and a matching OVMF code/variables pair. Encrypted
lifecycle and replay tests also require the Python `cryptography` package. Override
`--code` and `--vars` for nonstandard paths. The tests create a temporary
192 MiB file by default, never accept a host disk as the destination, disable networking,
and reboot without the CD-ROM. Use only locally built, disposable test images.
Run `make lifecycle-test` for all four guest commands against existing ISOs.
Override `LIFECYCLE_SERVER`, `LIFECYCLE_DESKTOP` and
`OVMF_ARGS='--code PATH --vars PATH'` for local preview artifacts and firmware.
The target deliberately does not rebuild the images.

By default the live ISO boots under BIOS. To qualify the live installer
under OVMF UEFI, run either command below. Setup installs to a disposable
disk, then the test removes the ISO and boots the disk under UEFI with a
fresh copy of the firmware variables.

```sh
python3 tools/test-installer.py build/loricaos-server.iso --live-uefi
python3 tools/test-installer.py build/loricaos-desktop.iso --desktop --live-uefi
```

For journal replay, use `--journal --replay offline` on server and
`--desktop --journal --replay boot` on desktop. Server also supports boot
replay. **Desktop offline journal replay is unsupported** in the installer
test because the offline recovery sequence uses the installed server menu.

```sh
python3 user/tests/auth-migration/run.py
python3 tools/test-install-media.py
bash tools/test-ext2-grow.sh
bash tools/test-ext2-repair.sh
python3 tools/test-installer.py build/loricaos-server.iso --large-disk
python3 tools/test-installer.py build/loricaos-server.iso --lifecycle --nvme4k
python3 tools/test-installer.py build/loricaos-server.iso --lifecycle --encrypted
python3 tools/test-installer.py build/loricaos-desktop.iso --lifecycle --desktop
python3 tools/test-installer.py build/loricaos-desktop.iso --desktop --audio --captures build/setup-captures
python3 tools/test-installer.py build/loricaos-desktop.iso --lifecycle --desktop --settings --documents
python3 tools/test-installer.py build/loricaos-desktop.iso --lifecycle --desktop --encrypted
python3 tools/test-installer.py build/loricaos-desktop.iso --journal --desktop --lifecycle --documents
python3 tools/test-installer.py build/loricaos-desktop.iso --desktop --journal --replay boot
python3 tools/test-installer.py build/loricaos-server.iso --journal --encrypted --nvme4k --replay boot
python3 tools/test-installer.py build/loricaos-server.iso --journal --encrypted --nvme4k --replay offline
```

With `--desktop --audio`, QEMU records the guest's HDA output to check
playback, mute, resume and silence after closing. Add `--captures DIR` to
retain the recording, guest logs and screenshots, and check the sky
brightness against the installation stages. The desktop lifecycle test
also checks that the live administrator password stays fixed and that a
new administrator password works on the installed disk.

The tests use two virtual CPUs by default. The encrypted desktop test
checks how many CPUs the installed kernel actually brought online. To
exercise encrypted writeback on both the first boot and a second cold
boot, run the following with an image containing the Aegis writeback fix.

```sh
python3 tools/test-installer.py build/loricaos-desktop.iso --desktop --encrypted --cpus 2 --signin-boots 2
```

Use `--cpus 1` for comparison. Earlier Aegis 2.0.0-alpha.2 builds could
stall after mounting the encrypted root when a filesystem flush raced
with another CPU opening a file.

`--large-disk` uses a new sparse 17 GiB disk, verifies that the plaintext
filesystem grew past the old ceiling, checks a sparse partition copy
and boots the disk. Use a host filesystem that supports sparse files.
The grow suite additionally creates a sparse 3 TiB file with a reduced
inode count, verifying the 2 TiB cap without writing a full disk.

The host suite mocks device I/O and includes a failed GPT readback. The
guest tests drive the real keyboard, check both GPT copies, check plaintext
filesystems offline, and sign in on the installed system. They are distinct
from the live-boot `ostest.sh` and `servertest.sh` checks.

`--lifecycle` attaches a second, patterned 160 MiB disk during Setup.
The test submits the *other* disk's name, cancels, and compares SHA-256
digests of both disks before trying again. It checks the non-target disk
after the install, then boots with only the target. The first session saves
`/home/river/untitled.txt` in Editor or the console, changes the login and
syncs. A fresh QEMU process must unlock an encrypted disk with the original
password, sign in with the new one, read the file and find no live home,
autologin or installer. After that VM stops, the host extracts the root
partition, decrypting encrypted volumes with the original test passphrase.
For both profiles it runs `e2fsck -fn` and uses `debugfs` to check that live
files are absent and the saved bytes match `riverdocument` exactly, with a
trailing newline only on server. Skipping this inspection fails the test.

On the plaintext desktop, `--documents` additionally replaces a file and
unlinks its replacement. After each `sync` the driver pauses the VM and
checks an extracted partition copy, then resumes it. The second boot
must preserve the journal's exact bytes and the absence of deleted names.
This is a regression gate, not a repair: the original Pass 13 images
with Aegis 1.6.0 fail it. Use a verified local candidate for qualification.
Use `--captures DIR` to keep Setup screenshots and `--jobs` for separate
terminal checks. Use the [isolated catalog tests](desktop-distribution.md#isolated-end-to-end-test)
for update interruption, rollback and completion on disposable server disks.

### Offline repair and interrupted writes

Run these from the repository root with the server ISO available. The recovery
targets use the server root and EFI images directly. They default to one vCPU
and accept `RECOVERY_CPUS=1` or `RECOVERY_CPUS=2`. Without the firmware pair
they use `OVMF`, which defaults to `/usr/share/ovmf/OVMF.fd`.

```sh
export PATH="$PATH:/usr/sbin:/sbin"
export OVMF_CODE=/usr/share/OVMF/OVMF_CODE_4M.fd
export OVMF_VARS=/usr/share/OVMF/OVMF_VARS_4M.fd
make recovery-test
make recovery-test RECOVERY_CPUS=2
make recovery-corrupt-test RECOVERY_CPUS=2
python3 tools/test-power-loss.py build/loricaos-server.iso --code "$OVMF_CODE" --vars "$OVMF_VARS"
```

`recovery-corrupt-test` clears a user file's block and inode allocation bits
and changes the ext2 free block count. It requires the guest to repair all
three errors, then checks the file bytes and runs `e2fsck -fn`.

The power-loss test uses Setup's experimental ext3 journal. It stages a
committed transaction followed by two blocks without a commit record using
`debugfs journal_write -c`. Only the committed change should survive replay.
It then sends QEMU SIGKILL during a guest copy, after observing the destination
inode grow on disk. Both cases boot the installed server, check preserved user
data and run `e2fsck -fn`. The interrupted copy must be an exact, incomplete
prefix of the source. SIGKILL leaves the host storage cache running.
