# LoricaOS

A capability-secured operating system built on the [Aegis](https://github.com/LoricaOS/Aegis)
kernel. LoricaOS supplies the userland, GUI stack (Lumen compositor, Glyph toolkit,
Citadel shell, Bastion display manager), package manager (herald), installer, and
root filesystem; Aegis enforces the no-ambient-authority security model beneath it.

The Aegis kernel is consumed as a **versioned artifact**, not built here — LoricaOS
fetches `aegis-<KERNEL_VERSION>.elf` (see `tools/fetch-kernel.sh`). The OS version
(`VERSION`) and the kernel version (`KERNEL_VERSION`) move independently.

**`v2.0.0-alpha.1` · [Stride](docs/v2-stride.md) is a source preview.**
The [alpha guide](docs/alpha.md) explains how to get the matching kernel,
toolkit and 22 desktop components. This is not an installer, an update or
a stable package set. [Distribution review is still on hold](docs/release-review.md).
For published images see the [1.6.2 walkthrough](docs/getting-started.md).
The [earlier preview guide](docs/v2-release.md) applies to Pass 10 only.
The [Forge development preview](docs/v2-creator.md) adds a native C toolkit,
project templates, split terminals, archives, USB controls and a live hardware check.
See [Desks and projects](docs/v2-studio.md) for session restore, search,
screenshots and clipboard history.

See the [v2 preparation roadmap](docs/v2-roadmap.md) for cross-repository
priorities, the desktop version inventory and the checks proposed for release.
For an app developer's first build, start with [the Glyph SDK sample and
platform checks](docs/v2-platform.md). These are preview instructions,
not a statement of hardware support.

### Releasing against a new kernel

`tools/kernel.sha256` pins `(version, asset, sha256)` and `fetch-kernel.sh` fails
closed on any mismatch. So the order matters:

1. Tag and publish the Aegis release first (`aegis.elf`, `aegis-arm64.elf`, and,
   when the microVM bundle is cut, `aegis-microvm.elf`).
2. Bump `KERNEL_VERSION` (and `MICROVM_KERNEL_VERSION` if that artifact moves).
3. Record the hashes **of the published assets** — not of a local build. A CI
   rebuild is not byte-identical to a local one, so a locally-derived hash will
   make every downstream build fail closed:

   ```sh
   curl -fsSLO https://github.com/LoricaOS/Aegis/releases/download/v<KVER>/aegis.elf
   sha256sum aegis.elf        # paste into tools/kernel.sha256
   ```

## Build

For current `main` with `PRERELEASE` present, follow the
[CI preview build](tools/ci/README.md). It verifies the 2.0 sources, kernel
images and desktop payloads separately from the stable distribution pins.

Use x86-64 Linux, GNU make 4.3+, GCC, binutils, `musl-gcc`, `nasm`, `xorriso`,
`mtools`, `dosfstools`, `e2fsprogs`, `gdisk` (for `sgdisk`), liblz4,
Python 3.11+ with Pillow, Rust with the `x86_64-unknown-linux-musl` target,
Git, curl, xz and wget. Build in a path without spaces. The normal desktop
target requires **published** packages matching `GLYPH_VERSION`; the existing
1.x lock is deliberately rejected, not silently mixed with v2 Setup.

```
make server-iso # build/loricaos-server.iso (no desktop dependencies)
make           # both profiles, after the coordinated desktop release
make test      # boot the desktop, server and separate capability test ISOs
make version   # LoricaOS <ver> (kernel <ver>)
make clean
```

The kernel can be cached at `vendor/aegis-<KERNEL_VERSION>.elf`. Setup uses
the checksum-pinned `references/zlib-1.4.tar.gz` for its private decoder.
The [x86 loader](tools/limine-x86/README.md) builds from a pinned release
archive. The source desktop also fetches a pinned libdeflate archive. Both
are cached under `vendor/`. See [boot measurements](docs/v2-boot-timing.md)
for full desktop and installed disk tests.

Normal x86-64 images omit the test programs, their policies and Vigil
services. Use `make selftest-iso` for the capability suite, `make soak-iso`
for graphical stress, `make ffsmoke-test` for H.264/AAC, or
`make diagnostics-iso` for the console probes (including the C++ fixture).
Use `make compute-iso` to check the [CPU matrix library](docs/cpu-compute.md)
with scalar, AVX2 and AVX-512 backends on the CPUs that support them.
Use `make transformer-iso STORIES_GGUF=/path/to/stories15M-q4_0.gguf`
for [native text generation](docs/transformer.md) with Stories15M, 42M or 110M.
The same target accepts the official Qwen2.5-0.5B-Instruct Q4_0 GGUF
for single-turn chat with `story --chat`.
The optional `transformer-nvidia-iso` target tests the full decoder on an
RTX 5070 with a matching local Aegis build and firmware. Use
`transformer-capacity-iso` to check the 1 GiB weight arena without a GGUF.
For example, run `python3 tools/migration-servertest.py build/loricaos-diagnostics.iso`.
These images are for testing, not installation. Provide VirtIO entropy in QEMU.
Run `python3 tools/test-soak.py build/loricaos-soak.iso build/soak-results`
with a new output directory. **The driver is part of the workload:** it
checks that each window paints and closes it through the normal UI. A
standalone unattended boot will time out rather than grant signal rights.
The 600-second test requires both panels, a moving clock, progress from
all five workers in every interval, clean reaps, `DONE` and no allocator
warnings. `serial.log` reports completed operations/errors per worker;
`painted.log` and `clocks.log` record the independent UI observations.
Run `python3 tools/test-soak-checks.py` to check the result parser.
For matched live and Setup measurements see the [Pass 13 comparison](docs/v2-passes.md#second-pass-13).

### Verified local kernel (x86-64 only)

For an unpublished kernel, supply **both** an absolute artifact path and its
trusted expected SHA-256 (obtained independently, not recomputed to bless an
unknown artifact):

```sh
make server-iso LOCAL_KERNEL=/absolute/path/hardened.elf \
    LOCAL_KERNEL_SHA256='<trusted-64-digit-sha256>'
```

The build checks the copied bytes and ELF64/x86-64 architecture before atomically
replacing `build/aegis-stripped.elf`. This is the same canonical input used by the
ISO, ESP, and `rootfs.manifest`'s `/etc/aegis/update/aegis.elf` payload; there is no
second, unverified override. Missing/empty pairs, missing files, and mismatches
stop the build without release fallback, even if an older destination exists.
Every kernel build invocation revalidates and recopies the selected input, so
downstream images rebuild too.

Local provenance is recorded in `build/.kernel-local` (source and SHA-256), not
in release pins or `build/.kernel-version`. It does not claim a published kernel
version; `KERNEL_VERSION` remains the release default, not the local identity.
The image and update package mark local inputs `local-<first 16 SHA-256 digits>`
in both `/etc/lorica-release` and `/etc/aegis/update/kernel-version`. This is
an artifact label, not the kernel's own runtime version.
Omit both overrides (and unset them if exported in your environment) to restore
the checksum-locked release kernel on the next build, removing local provenance.
This only selects an artifact: it does not build, publish, or sign a kernel, or
establish that it boots. ARM/direct-script local support is not included.

Host-only regression check: `bash tools/test-local-kernel.sh`.

## Installing LoricaOS

These instructions describe the current source, not the 1.6.2 download.
Use a [blank VM disk](docs/v2-release.md#try-an-installation-on-a-blank-vm-disk)
for testing. No in-place upgrade from 1.6.2 is qualified.

On the live desktop open **Install LoricaOS** or press Ctrl+Alt+I.
Setup opens full screen and plays *The Far Shore*. Choose **Mute music**
in the upper right for a quiet installation. Setup supplies the fixed live
administrator password automatically. The console `installer` still asks
for it. Both use the same disk writer. All installs support UEFI. On
unsigned x86-64 development media with a matching kernel, Setup can also
install a BIOS loader on 512-byte logical sector disks. Check the boot
modes shown by Setup before ejecting the ISO.

This is a whole-disk install, not a dual-boot or partition editor. Back up
the disk first. Check its name and capacity, then type its exact name at
review to authorize erasure. With the [matching storage candidate](docs/v2-storage.md),
Setup grows ext2 to at most **2 TiB**. Older images still have their original
limits; installing a new kernel does not resize a disk. Encryption is on by default:
retain the account password you chose at installation for boot-time unlock.
Changing the login password later does not change that unlock key.

After installation, use `adminpw --login USER` to reset a login with
administrator approval. Plain `adminpw` changes only the administrator
password. Neither command changes disk unlock.

See [Setup, media format and disposable-disk tests](docs/installation.md).

## Live session credentials

| | |
|---|---|
| login | `live` |
| password | `live` |
| admin password | `administrator` |

The admin password unlocks **capability elevation** (Settings, the installer,
`aegisctl`) in the live session. You can change it only after installation. There is no root to log in as — `uid=0` is
cosmetic under Aegis and grants no authority by itself. On installed systems
the installer sets your own user + admin passwords (the admin password may be
separate, or default to your account password), and `adminpw` changes the
admin credential later; the live defaults above apply only to the ISO.

## Herald state

Herald keeps its installed database, ownership lists, and recovery transaction
under `/etc/aegis/herald`, where writes require INSTALL authority. Downloads and
reverified repository lists remain under `/var/lib/herald`. The system-update
marker lives at `/etc/aegis/update/pending`.

`lorica-update` can finalize a signed release with the **same** installed
kernel. A different kernel also needs a matching UEFI boot configuration
and loaders. The updater leaves the boot partition untouched and directs
you to `herald recover rollback` in that case. See
[updates and recovery limits](docs/installation.md#updates-and-recovery).

Legacy `/var/lib/herald/{db,owners,transaction}` state is never imported or
recovered: an unelevated uid-0 process could have forged it. Transition using a
rebuilt image with its trusted package database; do not copy legacy metadata
into the protected directory or resume a legacy transaction with the new client.
System-release packages using the old update marker must also be rebuilt.
