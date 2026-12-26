# Try LoricaOS 1.6.2 in a VM

Use the [published 1.6.2 release](https://github.com/LoricaOS/LoricaOS/releases/tag/v1.6.2)
for this walkthrough. The 1.7.0 source tree and v2 development screenshots
are **not** what you will download. Use an offline VM, not real disks,
secrets or important files. This is experimental software.

For a quick look, [try the 1.6.2 desktop in your browser](https://loricaos.org/try/?version=1.6.2).
Allow about 49 MB for the emulator, firmware and ISO. The guest is offline;
stopping it discards your session. The steps below use a local QEMU window.

## Download and check one image

On a Linux desktop with a graphical QEMU x86-64 build, `curl` and GNU coreutils,
open a terminal in an empty directory. For the text console, set `profile=server`
instead. Both profiles run under software emulation; KVM is not required.

```sh
set -eu
profile=desktop
base=https://github.com/LoricaOS/LoricaOS/releases/download/v1.6.2
iso=loricaos-$profile-1.6.2.iso
curl -fLO "$base/$iso"
curl -fLO "$base/SHA256SUMS-1.6.2.txt"
sha256sum -c --ignore-missing SHA256SUMS-1.6.2.txt
```

Require the **selected filename** followed by `OK` before continuing. The
checksum list also covers the other ISO and a separate microVM archive.
On macOS, run `shasum -a 256 "$iso"` and compare all 64 characters with
the corresponding line in the list. A checksum catches a bad download;
it is not an independent signature from the publisher.

| Profile | Filename | Bytes |
| --- | --- | ---: |
| Desktop | `loricaos-desktop-1.6.2.iso` | 45,707,264 |
| Server | `loricaos-server-1.6.2.iso` | 30,961,664 |

## Boot without a disk

In the same terminal, run:

```sh
qemu-system-x86_64 -machine q35 -accel tcg -cpu max -smp 2 -m 1536M \
  -vga std -nic none -no-reboot -boot order=d -cdrom "$iso" \
  -object rng-random,id=rng0,filename=/dev/urandom \
  -device virtio-rng-pci,rng=rng0
```

Use the **QEMU window** for both profiles. If it cannot open a display,
use a QEMU build with a local display backend. Click inside the window
before typing. The command attaches no writable disk or network adapter.

- **Desktop:** the published ISO signs in `live` automatically. Look for
  **About LoricaOS** showing **1.6.2**. Press `Ctrl+Alt+T` for the dropdown
  terminal. Use the dock for apps; the v2 Overview shortcut is not part of
  this walkthrough.
- **Server:** at `login:` enter `live`, then `live` at `password:`.
  Nothing is echoed while you type the password.

![Published 1.6.2 desktop in QEMU, with About LoricaOS above the dock](v2-release-1.6.2.png)

Type `pwd` and press Enter. Expect `/home/live`. On the console,
`cat /etc/lorica-version` should print `1.6.2`. You don't need administrator
approval for either check. Close the VM to discard changes. Boot the same
command again for a fresh session.

## Limits and upgrades

- This checks two x86-64 live ISOs. Neither this test nor an Aegis driver
  demonstrates physical PC, Wi-Fi, ARM64, Raspberry Pi or cloud support.
- The package feed could not be verified during release review. No downloads
  inside the guest are needed. Don't change trust keys to work around a failed
  sync. Desktop File menu actions can fail on this release.
- Don't use the new Setup or recovery instructions on 1.6.2. No in-place
  upgrade to a v2 preview is qualified. Back up personal files independently;
  never import an older Herald database, owner lists or pending transaction
  into a new installation.
