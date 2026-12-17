# SDK and platform tests

[Pass 10 results and exact image hashes](v2-passes.md#10--platform-qualification) ·
[Desktop distribution](desktop-distribution.md) · [Roadmap](v2-roadmap.md)

## Build your first app

Milestone is a small progress tracker in `glyph/examples/milestone`. It uses
the public window, control and document APIs. It has no system-package
privileges, no capability requests and no entry in `components.list`.

![Milestone after completing three tasks and undoing one](v2-platform-milestone.png)

**Inputs:** use a clean x86-64 Linux workspace with Bash, GNU make, GCC,
binutils, GNU coreutils, `file`, `sed`, `tar`, `gzip`, `curl` and Python
3.11+. On Alpine install `build-base` including `musl-dev`, GNU `tar`,
`coreutils`, `gawk`, `sed`, `gzip`, `file`, `bash`, `curl`, `python3`
and `diffutils`. Use absolute paths without spaces for the build root. Start in
LoricaOS with the matching **development** Glyph checkout next to it.
This preview is not published. The public `glyph-1.2.3` archive predates
the new controls; do not substitute it or put a locally built SDK into a
release cache. Use a clean copy per architecture.

```sh
set -eu
os=$PWD
glyph=$(cd ../glyph && pwd)
work=$(mktemp -d)
bash tools/build-musl.sh
export MUSL_CC="$os/build/musl-dynamic/usr/bin/musl-gcc"
make -C "$glyph" artifact MUSL_CC="$MUSL_CC"
archive="$glyph/dist/glyph-$(cat "$glyph/VERSION").tar.gz"
sha256sum "$archive"
for name in a b; do
    dest="$work/$name"
    mkdir -p "$dest/toolkit"
    cp -R "$glyph/examples/milestone/." "$dest/"
    tar -xzf "$archive" -C "$dest/toolkit" --strip-components=1
    make -C "$dest" MUSL_CC="$MUSL_CC"
done
export SDK_PACKAGE_DIR="$work/a/build/x86_64"
cmp "$SDK_PACKAGE_DIR/milestone.hpkg" "$work/b/build/x86_64/milestone.hpkg"
python3 tools/sdk_package.py "$SDK_PACKAGE_DIR/milestone.hpkg"
tar -tf "$SDK_PACKAGE_DIR/milestone.hpkg"
sha256sum "$SDK_PACKAGE_DIR/milestone.hpkg"
```

`tools/build-musl.sh` verifies musl 1.2.5 and applies the exact OS changes;
do not replace it with the host's libc. After building the SDK, the app
only needs the unpacked archive, compiler, strip tool, Python and make.
`cmp` compares app packages for the **same** target and inputs. Neither
installer timestamps, signatures nor SDK tarball metadata are expected
to be identical between builds. Debug symbols stay in `milestone.debug`.
If the builder and VM host are different, transfer the `.hpkg` and
its SHA-256, verify the copy and set `SDK_PACKAGE_DIR` to its new parent.
Keep debug symbols on the builder. The VM host does not recompile the app.

## Install, debug and uninstall

For this part use a matching x86-64 preview build environment. In addition
to the OS dependencies, install `nasm`, `xorriso`, `mtools`, `dosfstools`,
`e2fsprogs`, `wget`, OpenSSL, `qemu-system-x86`, OVMF and a local
[Chancery](https://github.com/LoricaOS/chancery/tree/42a22cd5f8d7b0f4c0f60360705cb7f33606d904)
build (`cargo build --locked --release` in Chancery). Use an isolated
checkout. Don't supply production signing keys or a publication target.

Set `CANDIDATE_PACKAGES` to a directory with the **18 default** preview
`.hpkg` archives, without the meta-package or extras. Use the
[protocol 2 source set](desktop-distribution.md#v2-rehearsal), not historical
Pass 09 archives. From a prepared `COMPONENT_ROOT` mirror, use:

```sh
unset HERALD_KEY CHANCERY_REPO
CC="$MUSL_CC" bash tools/build-ffmpeg.sh
OUT="$work/packages" bash tools/build-desktop-packages.sh x86_64 image
mkdir "$work/candidate"
for id in $(python3 tools/desktop_packages.py list); do
    cp "$work/packages/$id.hpkg" "$work/candidate/"
done
export CANDIDATE_PACKAGES="$work/candidate"
```

Use the same reviewed `LOCAL_KERNEL` and `LOCAL_KERNEL_SHA256` pair as
the preview, or the build will use the published x86 kernel. These are
different inputs. The published ELF does not contain the preview's ext2
and signal changes. The [build instructions](../README.md#build) explain
local inputs. Export both variables before invoking make. Set `CH` to the
absolute Chancery binary path. Adjust the
firmware pair together if your OVMF package names them differently.

```sh
export CH="$(cd ../chancery && pwd)/target/release/chancery"
export OVMF_CODE=/usr/share/OVMF/OVMF_CODE_4M.fd
export OVMF_VARS=/usr/share/OVMF/OVMF_VARS_4M.fd
make sdk-test-media CANDIDATE_PACKAGES="$CANDIDATE_PACKAGES" \
    SDK_PACKAGE_DIR="$SDK_PACKAGE_DIR"
python3 tools/test-catalog.py build/catalog-test/sdk.iso \
    --sdk "$SDK_PACKAGE_DIR/milestone.hpkg" \
    --code "$OVMF_CODE" --vars "$OVMF_VARS" --captures "$work/screens"
```

This is a **test-only** ISO. Its catalog contains just the sample, signed
at the repository level. Its Herald binary trusts a disposable public key;
no private key goes into the ISO. The test creates its own blank disk,
installs the desktop and boots without the ISO. It checks the installed
executable and descriptor byte-for-byte, ownership, absence of a capability
file, the exact package hash, and `$HOME/.milestone` across removal and
reinstallation. The script never needs a physical disk or external network.

For an interactive run, boot the same ISO in a disposable VM, with no
network. Sign in as `live` / `live`, or install on a blank **virtual**
disk and use the account you created. In Terminal:

```sh
herald sync
herald install milestone
```

Enter the guest's admin password when prompted. Use Alt+Space, type
`milestone`, press Enter, then try Enter, Space, Enter, Tab, Enter.
Expect **2 of 5 tasks**. Escape closes it. `herald remove milestone`
leaves the user's progress alone. On the installed system, reinstall and
check it again. The live ISO alone does not retain files across restarts.

Edit the copy of `main.c` in `$work/a`, rerun make and the package check,
regenerate the **test fixture** and rerun the guest test. Preserve the
old debug binary with the corresponding package hash. Inspect
`$work/screens/install.log` for `[MILESTONE]` messages. For a guest
address use `addr2line -f -e "$SDK_PACKAGE_DIR/milestone.debug" ADDRESS`.
Changing the app ID, version, policy or files also requires changing
the sample-specific expectations; this isn't a general signing service.

## Platform checks

Start in the OS checkout with `os=$PWD` and `work=$(mktemp -d)` if
not continuing the sample session. Use Python 3.11+, QEMU, `debugfs`
and `e2fsck` on PATH. Use fresh capture
directories. `tools/test-platform.py` copies the disk, checks the exact
bytes after each stop and ends with read-only `e2fsck -fn`. A failed
check returns nonzero even after two successful sign-ins. These are
cold starts after a VM stop, not guest-initiated clean shutdowns.

**Reference profiles.** Run the normal [installer tests](installation.md)
on the manual-login desktop and server, not a fixture with a test catalog.

```sh
python3 tools/test-installer.py "$SERVER_ISO" --lifecycle --jobs \
    --code "$OVMF_CODE" --vars "$OVMF_VARS"
python3 tools/test-installer.py "$DARK_ISO" --desktop --session --jobs \
    --lifecycle --documents --code "$OVMF_CODE" --vars "$OVMF_VARS"
python3 tools/test-network.py "$DARK_ISO" --model all --captures build/net-normal
python3 tools/test-network.py "$DARK_ISO" --model all --start-down --captures build/net-delayed
```

Repeat both link schedules on the light ISO in different capture directories.
Keep each result, including `REVIEW` and failed transfers. See the
[hardware procedure](v2-passes.md#hardware-follow-up) for physical adapters.

**QEMU microVM.** `make microvm-image` builds a server base. Alternatively,
use the exact base from an existing server ISO as below. Never share a
writable disk between running VMs. Do not use an ARM64 or LSA image here.

```sh
mkdir -p build
xorriso -osirrox on -indev "$SERVER_ISO" -extract /boot/rootfs.img "$work/server.img"
bash tools/build-microvm-image.sh "$work/server.img"
mkdir "$work/pvh"
tar -C "$work/pvh" -xzf "build/loricaos-microvm-$(cat VERSION).tar.gz"
python3 tools/test-platform.py microvm "$work/pvh" --captures "$work/pvh-test"
```

**Linux-hosted LSA.** The upstream launcher's default requires Firecracker
and working KVM. For offline software emulation use the separate launcher
patch below. Use GNU `timeout` (BusyBox's watchdog can still match `pgrep`
after QEMU exits), procps, e2fsprogs, Bash, GNU coreutils and QEMU x86
system emulation. Only use a trusted distro: LSA sources `distro.conf`.
The moving `loricaos-latest` URL is not a version; stop if the hash differs.

```sh
git clone https://github.com/LoricaOS/lsa.git "$work/lsa"
git -C "$work/lsa" checkout --detach fc5d1657884223ebd343bbf15fd86cb8cbaa991f
git -C "$work/lsa" apply "$os/docs/lsa-pass10.patch"
curl -fL https://github.com/LoricaOS/lsa/releases/download/loricaos-latest/loricaos-x86_64.tar.gz \
    -o "$work/distro.tar.gz"
echo "28370b2e3848b8af8219797eee31c8c7f3703656ebbf151a36f5eba51eed880e  $work/distro.tar.gz" | sha256sum -c -
LSA_BACKEND=qemu sh tools/test-lsa.sh "$work/lsa/host/lsa" "$work/distro.tar.gz"
```

For a separate KVM run set `LSA_BACKEND=firecracker` and
`LSA_FIRECRACKER=/absolute/path/to/firecracker`. The test uses a throwaway
`LSA_HOME` and disables networking for both backends. The actual distro
version comes from `lsa list`; the OS microVM's version is unrelated.

**ARM64 virt.** Use the same desktop source mirror, a clean OS build
directory, GCC/binutils for `aarch64-linux-gnu`, QEMU system ARM and
`qemu-efi-aarch64`. The OS downloads the locked ARM64 ELF, not a kernel
checkout. The native Pi build is separate.

```sh
unset LOCAL_KERNEL LOCAL_KERNEL_SHA256 CC AR STRIP FFI
git clone https://github.com/LoricaOS/coreutils.git "$work/coreutils"
git -C "$work/coreutils" checkout --detach aefa60d5006958178e209e16d14ea8bfa6498827
git -C "$work/coreutils" apply "$os/docs/coreutils-pass10.patch"
export COREUTILS="$work/coreutils" ARM64_CROSS=aarch64-linux-gnu-
export FW=/usr/share/AAVMF/AAVMF_CODE.fd
OUT="$PWD/build/arm64-images" bash tools/build-arm64-release.sh
(cd build/arm64-images && sha256sum -c SHA256SUMS)
for p in server desktop; do
    python3 tools/test-platform.py "arm64-$p" "build/arm64-$p" --firmware "$FW" \
        --live "build/arm64-images/loricaos-$(cat VERSION)-arm64-$p.iso" \
        --captures "$work/live-$p"
done
# Run separately: each currently reports e2fsck status 4 after the workload.
python3 tools/test-platform.py arm64-server build/arm64-server --firmware "$FW" --captures "$work/disk-server"
python3 tools/test-platform.py arm64-desktop build/arm64-desktop --firmware "$FW" --captures "$work/disk-desktop"
```

`boot.iso` has **no root module**. Use it with a private copy of the
full `rootfs.ext2`. The live ISO contains a trimmed module which takes
precedence over the disk. Use `virt,gic-version=3,acpi=off` with a
VirtIO entropy device: without a device tree the test firmware did not
expose PCI to Aegis. First-boot setup is on serial. This is not the
x86 graphical installer. For ARM64 sample builds, see the separate
`glyph/examples/milestone/README.md` and use `build/musl-arm64/bin/aarch64-musl-gcc`.

**Pi 5.** Use the native `pi5-kernel.img` from a separate build, not the
UEFI kernel. See the `pi5` job in [build.yml](../.github/workflows/build.yml)
for the release-tag build. On Linux with `sfdisk`, dosfstools and mtools, supply an
unused **file** path. No device or host mount is required.

```sh
bash tools/build-pi5-sdimg.sh "$PI5_KERNEL" \
    build/arm64-desktop/isodir/boot/rootfs.img "$work/pi5.img"
sfdisk -d "$work/pi5.img"
mdir -i "$work/pi5.img@@1048576" ::/
```

The packer checks the DTB and optional overlay against the firmware
revision in the script, then compares the files read back from the final
partition. This is not proof of a boot. Record board revision, EEPROM
firmware, storage and power, console log, input,
display, setup, app workload, cold restart and separate Ethernet/Wi-Fi
checks. A RAM-backed root alone cannot demonstrate persistence.

## Component releases

`tools/component-workflows.py` renders the standalone workflows from one
recipe. The checkout and release action are pinned. The OS toolchain comes
from published commit `b302c30e5cef02d7e7860d84e1745385df3abcce` on Ubuntu
24.04 (glibc), not from this unpublished tree. Video alone builds FFmpeg.
Glyph runs tests and builds Milestone; coreutils needs no Glyph. The release
tag must match `VERSION`. Each repository still owns its release, not the
OS workflow. Generated files don't imply compatible SDK pins.

```sh
# Use a disposable mirror containing all 22 components, coreutils and Glyph.
python3 tools/component-workflows.py --patch "$COMPONENT_ROOT" > "$work/ci.patch"
python3 tools/component-workflows.py --write "$COMPONENT_ROOT"
python3 tools/component-workflows.py "$COMPONENT_ROOT"
actionlint .github/workflows/build.yml "$COMPONENT_ROOT"/*/.github/workflows/release.yml
```

Check mode fails on drift. `--write` only migrates the audited originals,
refusing independent changes before writing. Review `--patch` when updating
already generated files. No signing key is required. Don't tag the
development trees until new SDK and component versions have been coordinated.
