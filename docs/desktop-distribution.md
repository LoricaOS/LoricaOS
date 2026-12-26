# Desktop packages and upgrade qualification

[V2 pass log](v2-passes.md) · [Herald state](../README.md#herald-state)

## What belongs where

- [components.list](../tools/components.list) defines the default desktop
  and the dependencies of `desktop`. The version and SHA-256 in each row
  lock the **released x86-64 payload**, not an arbitrary rebuild. Relock
  deliberately only after reviewing new released artifacts. The current
  dependency line uses 243 of 255 bytes available in Herald.
- [catalog-extras.list](../tools/catalog-extras.list) adds Feeds and three
  optional games to both catalogs, never to `desktop`. Catalog builders
  require their sources too. The system update package is x86-64 only.
- Live Setup, desktop theme overrides, autologin and install media are
  image content, not owned by those desktop packages. The installed server
  acquires the packaged artwork, not the image-only theme, when converted
  to a desktop. The server retains its existing ESP and boot-mode inference.
  A candidate ISO deliberately omits the distribution meta-package.
- Both ISO profiles record package file paths relative to `/` in
  `/etc/aegis/herald/owners/<id>.list` for installed desktop packages.
  These are package files, not directories. Do not import old state.
- Lumen alone owns `/usr/share/fonts/LoricaSans-Regular.ttf` and
  `/usr/share/fonts/LoricaMono-Regular.ttf`. The [OS copies](../assets/)
  are the reference bytes for package validation, host tests and site
  staging. Update both repositories together. Never overlay fonts after
  verification: that would make the installed payload differ from its
  package. Rebuild all graphical clients, including optional apps, with
  the same fresh Glyph SDK. Font paths are compiled into each executable.
- Lumen also owns the Afterglow prints (`/usr/share/wallpaper.png` and
  `/usr/share/dawn.png`) and `/usr/share/ridge.png`. The OS supplies
  [20 application icons](v2-afterglow.png). The assembler uses the
  theme directory for package-owned and optional bundle paths. Keep
  optional apps out of the default package list even when their theme
  icons are present.

## V2 rehearsal

For `v2.0.0-alpha.1`, start with the [source alpha instructions](alpha.md).
The distribution kernel and package releases assumed below are not available
for this snapshot. The alpha refuses catalog and system-update packaging.

This builds **unsigned, local** x86-64 media. No published pins, keys or
component checkouts are changed. The first v2 set uses `VERSION=2.0.0` for
the OS and each package. The SDK is independently pinned by `GLYPH_VERSION`.
The old 1.x packages cannot participate, even in a partial candidate.

**Kernel prerequisite:** the current development Vigil requires Aegis
[login scopes](v2-sessions.md#kernel-login-scopes) (syscall 523), with
the matching Bastion and Lumen handoff. The release rehearsal below
requires a published kernel with that ABI. An old kernel will refuse
login launches; don't substitute one to get past missing pins. For local
qualification only, use the separately verified `LOCAL_KERNEL` and
`LOCAL_KERNEL_SHA256` pair as in the [pass log](v2-passes.md#143-login-scopes).
An unpublished kernel cannot pass `check-release.py`'s pin check.

Use a clean Ubuntu 24.04 x86-64 checkout with the [build tools](../README.md#build),
QEMU and Python 3.12 (tar extraction filters). Place the reviewed v2
`glyph`, `lumen`, `bastion`, `citadel-dock`, `lumen-shell`,
`lumen-applications-menu` and `lumen-dbg` trees next to LoricaOS. Public
branch heads are **not** those sources yet. Start inside LoricaOS:

```sh
set -eu
unset LOCAL_KERNEL LOCAL_KERNEL_SHA256 HERALD_KEY CHANCERY_REPO GLYPH CC AR STRIP FFI
work=$(mktemp -d)
export CXX_TOOLCHAIN_PREFIX="$work/cxx" CXX_TOOLCHAIN_CACHE="$work/xtc"
export COMPONENT_ROOT="$work/components" REHEARSAL_PACKAGES="$work/packages"
python3 tools/stage-v2-apps.py "$COMPONENT_ROOT"
for name in glyph lumen bastion citadel-dock lumen-shell lumen-applications-menu lumen-dbg; do
    ln -s "$(cd "../$name" && pwd)" "$COMPONENT_ROOT/$name"
done
python3 tools/component-workflows.py "$COMPONENT_ROOT" glyph $(python3 tools/desktop_packages.py list --extras)
rustup target add x86_64-unknown-linux-musl
make build-musl build/ffmpeg-install/lib/libavformat.a
OUT="$REHEARSAL_PACKAGES" bash tools/build-desktop-packages.sh x86_64 image
make desktop-rehearsal server-iso
v=$(cat VERSION)
cp build/desktop-rehearsal/desktop.iso "$work/loricaos-desktop-$v.iso"
cp build/loricaos-server.iso "$work/loricaos-server-$v.iso"
(cd "$work" && sha256sum *.iso > SHA256SUMS)
python3 tools/check-release.py --desktop "$work/loricaos-desktop-$v.iso" \
    --server "$work/loricaos-server-$v.iso" --sums "$work/SHA256SUMS" \
    --rehearsal-packages "$REHEARSAL_PACKAGES" \
    --sdk "$REHEARSAL_PACKAGES/glyph-$(cat GLYPH_VERSION).tar.gz" \
    --manifest "$work/rehearsal.json"
python3 tools/test-desktop.py "$work/loricaos-desktop-$v.iso" --launcher --windows
python3 -B tools/test-afterglow.py "$work/loricaos-desktop-$v.iso" --captures "$work/afterglow"
python3 -B tools/test-workspace.py "$work/loricaos-desktop-$v.iso" --captures "$work/stride"
bash tools/servertest.sh "$work/loricaos-server-$v.iso"
```

The [handoff tool](../tools/stage-v2-apps.py) verifies the [16 source
archives](../tools/v2-apps.list) and applies patches in order. These
include the [Wave 3 session handoff](v2-session-clients.patch),
[power confirmation](lumen-settings-pass143.patch),
[test-only update preview](lumen-settings-pass144.patch),
[Lorica font handoff](v2-font-clients.patch), [Files](lumen-filemanager-pass145.patch),
[Editor](lumen-editor-pass145.patch), [Appearance](lumen-settings-pass149.patch),
[application menus](v2-afterglow-menus.patch), then the
[shortcut guide](lumen-settings-pass149keys.patch), [Editor tabs](lumen-editor-pass145tabs.patch),
[Files views](lumen-filemanager-pass145views.patch), [operations](lumen-filemanager-pass145ops.patch),
[everyday](v2-stride-everyday.patch) and [catalog](v2-stride-catalog.patch)
reviews. It updates the standalone SDK checks, package metadata and CI, and writes a **new**
directory. `--archives DIR` uses previously downloaded `<id>-<commit>.tar.gz`
files instead. Review each generated tree against its listed base in its
own repo. Once all changes are integrated, use fresh checkouts instead of
the handoff step. The four optional apps are not installed by `image`.

`desktop-rehearsal` requires all default archives and the exact desktop
meta-package, without falling back to the release cache. It uses live
autologin like the distribution target. The signed catalog is **not**
checked in rehearsal mode. Run the [distribution check](release-review.md)
again after publication of the prerequisites. Never use rehearsal hashes
to populate `components.list`.

## Local build and verification

Use a Linux builder with the normal OS dependencies, both musl sysroots,
the ARM64 cross tools and a local build of [Chancery](https://github.com/LoricaOS/chancery).
Set `COMPONENT_ROOT` to a directory of mirrored component trees, including
`glyph`. Set `CH` to the absolute path of the Chancery binary and `HERALD_KEY`
to an isolated **test** signing key outside the checkout. Do not put private
keys into the build output. `OUT` must be new or empty. Use a clean build
directory per run; the manifests are checked against each source `VERSION`.

```sh
unset CHANCERY_REPO
bash tools/check-desktop-parity.sh                  # plans only
bash tools/test-desktop-candidate.sh
python3 tools/test-desktop-packages.py
OUT="$PWD/build/review-x86" bash tools/build-x86-hpkgs.sh
OUT="$PWD/build/review-arm" bash tools/build-arm64-hpkgs.sh
bash tools/check-desktop-parity.sh build/review-x86 build/review-arm
```

The [builder](../tools/build-desktop-packages.sh) uses a disposable source
tree per run, so neither existing SDKs nor old executables can satisfy a
failed build. `CC`, `AR`, `STRIP`, `ARM64_CROSS` and `FFI` can select an
architecture-specific compiler, tools and FFmpeg prefix. The default
ARM64 image uses `image` mode: no extras, catalog signing or publication.
Missing required sources, build failures and missing expected outputs are
fatal. Don't point a development run at a production `CHANCERY_REPO`.

The [verifier](../tools/desktop_packages.py) checks manifest identity,
architecture, versions, launch paths, actual ELF machine, service files,
dependencies and unique ownership. It reports payload fingerprints and
compares cross-arch paths, owners and non-executable contents. The SDK
version and protocol-header SHA-256 in each manifest must match Setup.
This checks build declarations, not executable behavior. Development
fingerprints are observations, not new pins.

## Isolated end-to-end test

Use a kernel containing the pass 03 ext2 change for both image builds
and the release package. A version string alone does not establish that
the ELF bytes match.
For an unpublished kernel, supply the absolute `LOCAL_KERNEL` and its
reviewed `LOCAL_KERNEL_SHA256` via the OS build's normal local input path.
Use the exact catalog archives for the comparison desktop:

```sh
set -eu
mkdir build/review-default
ids=$(python3 tools/desktop_packages.py list)
for id in $ids; do cp "build/review-x86/$id.hpkg" build/review-default/; done
make desktop-candidate CANDIDATE_PACKAGES=build/review-default
make catalog-test-media CATALOG_PACKAGES=build/review-x86
python3 tools/test-installer.py build/catalog-test/server.iso \
    --catalog-desktop build/desktop-candidate/desktop.iso
```

Use `--code` and `--vars` for non-default OVMF paths. The fixture builds
an independent Herald client for a temporary Chancery repository. It copies
only `dists/` and `pool/` into a disposable server image. The real guest
client uses curl's `file://` transport, checks the Release signature and
hashes, and resolves the desktop dependencies. The installed database and
two release files start at a synthetic `0.0.0`; this is not an old OS.
The test creates a user document, powers off at the pending-kernel handoff,
then verifies rollback before running `lorica-update` from scratch. A
matching-kernel upgrade must finalize. The test compares the release files,
package record, staged kernel, entire 8 MiB ESP and document after reboot.
It also installs the desktop, cycles an optional package and checks that
Editor can reopen and save the existing document after graphical sign-in.
**Never distribute this server ISO.** Its catalog, anchor and installed
version fixture are for this test only.

For a negative test, make a **separate isolated catalog** with a valid
`loricaos-release` package built against a different reviewed x86-64 ELF.
Keep the comparison desktop, the server image's own kernel and all other
packages the same. Rebuild `catalog-test-media` with that catalog and add
`--expect-kernel-change` to the Python command. This test requires an
explicit refusal, intact pending state and unchanged ESP, followed by
another reboot, authenticated rollback and comparison with the original.
The two fixtures must never be published or share a public pool slot.

The installed Limine configuration pins the hashes of **both** padded
kernel slots, and the EFI loaders enroll that configuration. An ELF-only
release cannot safely replace either slot. Until a coordinated boot-chain
update exists, `lorica-update` reads the ESP but never writes it. Do not
use `herald recover complete` as a substitute for the kernel comparison.
Rebuild the signed system package with the [matching release metadata](v2-updates.md#a--herald-compatibility)
for local tests. Do not overwrite a published pool slot.

## Release and rollback

The OS maintainer reviews the component versions, new release fingerprints,
test results and supported upgrade paths. The Chancery signing operator
builds and signs a separate staged tree. The catalog operator responsible
for [herald-repo](https://github.com/LoricaOS/herald-repo) must retain the
last complete signed tree and restore it as a unit if promotion fails.
Confirm the named operators before release. Never replace an existing
id/version/architecture with different bytes. The optional `CHANCERY_REPO`
hook preflights existing pool files but is not a transaction across the two
architectures. Use only an isolated staging copy, verify both served indexes
from the [configured source](../rootfs/etc/herald/sources.list), and require
explicit approval before any public promotion. Restoring a catalog does not
downgrade installed machines; repair an already shipped bad package with a
newer version.

| Source installation | Supported transition |
| --- | --- |
| Tags 1.0.0, 1.1.0, 1.2.0–1.2.2, 1.3.0, 1.5.0, 1.6.0–1.6.2 | Back up user files and reinstall. These tags use `/var/lib/herald` for the database. Never migrate those DB, owner or transaction files. |
| 1.7.0 source tag / local previews | Protected path present; no published in-place upgrade has been qualified. Use a fresh test disk or back up and reinstall. |
| Unknown or custom builds | No inferred support from the version string. Verify a protected-state baseline or reinstall. |

`herald recover rollback` applies to a genuine pending transaction on a
protected-state installation. It is not an upgrade path from legacy state.
