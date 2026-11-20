# LoricaOS

A capability-secured operating system built on the [Aegis](https://github.com/LoricaOS/Aegis)
kernel. LoricaOS supplies the userland, GUI stack (Lumen compositor, Glyph toolkit,
Citadel shell, Bastion display manager), package manager (herald), installer, and
root filesystem; Aegis enforces the no-ambient-authority security model beneath it.

The Aegis kernel is consumed as a **versioned artifact**, not built here — LoricaOS
fetches `aegis-<KERNEL_VERSION>.elf` (see `tools/fetch-kernel.sh`). The OS version
(`VERSION`) and the kernel version (`KERNEL_VERSION`) move independently.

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

The x86-64 build uses host GCC and binutils, an in-tree musl build, and a
separately downloaded Bootlin musl C++ toolchain. Install GNU Make, NASM
(for FFmpeg), `xorriso`, `mtools`, `dosfstools`, e2fsprogs, Python 3, Git,
`curl`, and OpenSSL. Building Rune also needs Cargo and the Rust
`x86_64-unknown-linux-musl` target. Boot tests need `qemu-system-x86_64`.
The build fetches the pinned Aegis kernel, Limine, and desktop components.

```
make           # build/loricaos-desktop.iso  (live, bootable)
make test      # build and boot the desktop, server, and capability-test ISOs
make version   # LoricaOS <ver> (kernel <ver>)
make clean
```

For an unprivileged x86-64 build and boot check, use writable paths for the
downloaded C++ toolchain, and build FFmpeg with the in-tree musl wrapper.
The desktop build also needs a signing key matching its trust anchor. For
local test images, use a throwaway checkout and follow the ephemeral-key setup
in the [CI workflow](.github/workflows/build.yml#L40-L59). Do not distribute
these images as production releases.

```sh
export CXX_TOOLCHAIN_PREFIX="$PWD/build/cxx"
export CXX_TOOLCHAIN_CACHE="$PWD/build/xtc"
bash tools/build-musl.sh
export PATH="$PWD/build/musl-dynamic/usr/bin:$PATH"
CC="$PWD/build/musl-dynamic/usr/bin/musl-gcc" bash tools/build-ffmpeg.sh
make test
```

### Tested x86-64 host toolchains

The LoricaOS 1.7.0 `make test` suite passed on the following hosts with
throwaway signing keys. The desktop reached the greeter, the server reached
console login, and the capability-test ISO passed.

| Build host | Host GCC | QEMU |
| --- | --- | --- |
| Debian 13 | 14.2.0 | 10.0.13 |
| CachyOS | 15.3.0 | 11.1.3 |
| CachyOS | 16.2.1 | 11.1.3 |

These are local build-and-boot results, not minimum requirements. The GCC
column covers the native C build, including musl and the C userland. The
kernel and desktop applications are pinned inputs, and the C++ and Rust
builds use separate toolchains. This check does not cover ARM64 images.

To supply a cached copy of the pinned kernel, put it at
`vendor/aegis-<KERNEL_VERSION>.elf`. A fully offline build also needs the
other downloaded inputs cached.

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
Omit both overrides (and unset them if exported in your environment) to restore
the checksum-locked release kernel on the next build, removing local provenance.
This only selects an artifact: it does not build, publish, or sign a kernel, or
establish that it boots. ARM/direct-script local support is not included.

Host-only regression check: `bash tools/test-local-kernel.sh`.

## Live session credentials

| | |
|---|---|
| login | `live` |
| password | `live` |
| admin password | `administrator` |

The admin password unlocks **capability elevation** (Settings, the installer,
`aegisctl`) in the live session. There is no root to log in as — `uid=0` is
cosmetic under Aegis and grants no authority by itself. On installed systems
the installer sets your own user + admin passwords (the admin password may be
separate, or default to your account password), and `adminpw` changes the
admin credential later; the live defaults above apply only to the ISO.

## Herald state

Herald keeps its installed database, ownership lists, and recovery transaction
under `/etc/aegis/herald`, where writes require INSTALL authority. Downloads and
reverified repository lists remain under `/var/lib/herald`. The system-update
marker lives at `/etc/aegis/update/pending`.

Legacy `/var/lib/herald/{db,owners,transaction}` state is never imported or
recovered: an unelevated uid-0 process could have forged it. Transition using a
rebuilt image with its trusted package database; do not copy legacy metadata
into the protected directory or resume a legacy transaction with the new client.
System-release packages using the old update marker must also be rebuilt.
