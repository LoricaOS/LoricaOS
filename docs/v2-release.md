# LoricaOS v2 preview · reviewer guide

**Hold for release.** This walkthrough is for the local Pass 10 x86-64
images, not a public download. If you just want to try LoricaOS, use
[the published 1.6.2 walkthrough](getting-started.md). The two desktops
look different and start differently.

For the newer experimental desktop, follow the separate
[Afterglow walkthrough](v2-afterglow.md). Do not mix its ISO or
checksums with the Pass 10 fixtures below.

## Check the preview

Use a disposable graphical QEMU environment. Obtain the images and the
[reviewed Pass 10 hashes](v2-passes.md#local-preview-artifacts) separately.
The walkthrough uses the dark desktop. Substitute `light` for the light,
motion-off fixture or `server` for the text console. **Do not** substitute
an ISO from a CI run, an older pass, or one of the catalog test fixtures.

```sh
iso=build/loricaos-v2-platform-dark.iso
sha256sum "$iso"                       # macOS: shasum -a 256 "$iso"
```

Stop if the full digest differs. QEMU 11.0.2, standard VGA, 2 virtual CPUs
and 1536 MiB are the review setup, not a minimum specification. Boot with
no hard disk and no networking:

```sh
qemu-system-x86_64 -machine q35 -accel tcg -cpu max -smp 2 -m 1536M \
  -vga std -nic none -no-reboot -boot order=d -cdrom "$iso" \
  -object rng-random,id=rng0,filename=/dev/urandom \
  -device virtio-rng-pci,rng=rng0
```

![Dark preview at the Welcome screen. The username field has keyboard focus.](v2-release-greeter.png)

1. In QEMU, type `live`, press Tab, type `live` again and press Enter.
   On the server use Enter at both prompts. No password is shown on the
   console. `pwd` should print `/home/live`.
2. On the desktop, press `Alt+Space`, type `calc` and press Enter. Enter
   `128*24` and press Enter. Expect `3072`. Lock with `Ctrl+Alt+L`. Type
   `live` and press Enter. The result should still be there. Esc closes
   Calculator. If a host shortcut gets in the way, click **Overview** in
   the top bar, or open the app from the dock.
3. Find `settings` the same way. Check **Appearance** and **System**.
   In the light fixture the panels and app should look like the picture
   below. Use arrows or Tab to move focus, Enter to select and Esc to
   close. `Ctrl+Alt+T` toggles Quick Terminal.
4. Expect **LoricaOS 1.7.0** and **Aegis 1.6.1** in System, not “2.0”.
   On the console compare `cat /etc/lorica-release` and
   `cat /etc/aegis/update/kernel-version`: the second file says **1.6.0**.
   The image uses a local kernel. Don't install an update based on either number.
5. `Ctrl+Alt+Q` opens sign-out. Enter cancels by default; Tab then Enter
   confirms. Closing QEMU discards the entire live session.

![Light preview in Settings: theme, accent, window glass and wallpaper choices](v2-release-settings.png)

## Try an installation on a blank VM disk

Only proceed in a **new test VM**. Never attach a physical disk, another OS
or an existing file you need. A live boot alone is not an install test.
Use the **dark desktop** or **server**, a new **192 MiB** raw file and a
matching x86-64 UEFI code/variables pair. The example uses Ubuntu's OVMF
paths. Set `code` and `vars` to the matching files on your host.

```sh
set -eu
code=/usr/share/OVMF/OVMF_CODE_4M.fd
vars=/usr/share/OVMF/OVMF_VARS_4M.fd
test -r "$code" && test -r "$vars" || exit 1
vm=$(mktemp -d)
echo "Keep this VM directory for the second boot: $vm"
cp "$vars" "$vm/vars.fd"
qemu-img create -f raw "$vm/disk.raw" 192M
run_vm() {
  qemu-system-x86_64 -machine q35 -accel tcg -cpu max -smp 2 -m 1536M \
    -vga std -nic none -no-reboot \
    -object rng-random,id=rng0,filename=/dev/urandom \
    -device virtio-rng-pci,rng=rng0 \
    -drive "if=none,id=target,file=$vm/disk.raw,format=raw" \
    -device virtio-blk-pci,drive=target "$@"
}
run_vm -boot order=d -cdrom "$iso"
```

Sign in as above. Open **Install LoricaOS** with `Ctrl+Alt+I`, or run
`installer` on the console. The live administrator password is
`administrator`. Follow [Setup](installation.md#installing). Stop unless
the only target is `vblk0` at 192 MiB. Back out once at review. On the
second attempt **the entire selected disk is erased**. Choose test-only
passwords. Preserve the original account password for encrypted boot,
even if you later reset the login. Close QEMU only after Setup finishes.

![Dark preview at Protect your system: encryption on, optional separate administrator password](v2-release-setup.png)

In the same terminal, boot the disk **without the ISO**:

```sh
boot_disk() {
  run_vm -drive "if=pflash,unit=0,format=raw,readonly=on,file=$code" \
         -drive "if=pflash,unit=1,format=raw,file=$vm/vars.fd"
}
boot_disk
```

Unlock if prompted. Sign in with the new account, not `live`. In the
console or Quick Terminal, run `echo review > note`, `cat note`, then
`sync`. After the prompt returns, shut down the VM and run `boot_disk`
again. Sign in and check `cat note` still prints `review`. If you see
Setup or a live account again, check that the ISO was removed. If firmware
can't find the disk, check the OVMF pair and use the same raw disk and
private variables, not a new VM directory.

## What you can rely on in this review

| Target | Evidence and limits |
| --- | --- |
| x86-64 QEMU desktop and server | Live sign-in, useful work, install and two disk-only UEFI boots on disposable disks. Light was checked live, not as a separate installed product. No production hardening or interactive SSH claim. |
| Network adapters | Offline works. Emulated E1000 and RTL8139 passed local downloads. VirtIO sometimes failed before the request; VMXNET3 returned bytes with warnings. No physical Ethernet or Wi-Fi sign-off. |
| microVM and LSA | Separate QEMU tests. No Firecracker or cloud-hypervisor claim. LSA used its own 1.3.0 guest and a patched Linux launcher. |
| ARM64 QEMU | Both profiles saved work across restart but failed the filesystem check. Input and logging limitations remain. Experimental only. |
| Pi 5 and physical PCs | Pi 5 image built only; no board qualification. No physical PC installation, audio, graphics or storage qualification. |

See the [platform evidence](v2-passes.md#10--platform-qualification) and
[release review](v2-passes.md#11--release-preparation). Enterprise services,
certification, attestation, Warden and a supported update channel are plans,
not deliverables in this image.

## Upgrade and recovery

**Don't upgrade a working installation to these images.** Back up personal
files and check the backup on a second system. Use a new disk for testing.
Keep the original VM and its firmware variables together; reverting means
starting that untouched copy, not installing an older package on the new disk.
Setup does not migrate data. No rollback is available after Setup starts writing.

- For 1.6.2 and other [legacy installations](desktop-distribution.md#release-and-rollback),
  never copy Herald DB, ownership or transaction state. Wait for coordinated
  install media. Neither a source tag nor a local preview qualifies for an
  in-place upgrade.
- The public feed is unverified. Don't run `lorica-update` on this preview.
  With a compatible signed release on a bootable, protected installation,
  only a matching kernel can finalize. For a pending kernel mismatch use
  `herald recover rollback`, **not** `herald recover complete`. This undoes
  a pending package transaction, not an installation.
- A lost unlock password, damaged disk or unbootable system needs an
  independent backup. Standalone recovery isn't an authenticated repair
  path. See [recovery limits](installation.md#updates-and-recovery).

## Independent walkthrough still required

For the eventual release, a tester outside the development team should start
on a clean host using **only** the staged site, downloads and public guide.
Record the URL, filenames, digests, host OS, QEMU and firmware versions,
profile, displayed versions, first unexpected step and restart result.
Repeat for both advertised profiles; test the served package and rollback
path on disposable copies. Report keyboard traps, missing focus, unreadable
text and unclear decisions. Don't send passwords, keys or disk contents.
An automated run by the release team does not count as that review.
