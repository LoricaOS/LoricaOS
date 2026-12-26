# Stride desktop boot measurements

Use the same QEMU version, firmware, CPU count and disk profile for each side of a comparison. The two commands below run the graphical installer on a new disposable disk and sign in on three disk-only UEFI boots. Provide matching firmware files with `--code` and `--vars` if the local OVMF files are elsewhere.

```sh
python3 tools/test-installer.py before.iso --desktop --cpus 2 --signin-boots 3 \
    --boot-timings before.json
python3 tools/test-installer.py after.iso --desktop --cpus 2 --signin-boots 3 \
    --boot-timings after.json --boot-baseline before.json
```

Repeat both commands with `--encrypted` and distinct output paths for an encrypted install. Add `--boot-regression-pct 10` to the second command to fail when either median increases by more than 10 percent. The default prints the difference without enforcing a limit. Keep first-boot and repeat-boot samples separate when analyzing initial setup. The harness reuses each installation for its repeat boots.

The report uses milliseconds from a single host monotonic clock. It records firmware launch of the boot entry, the first kernel serial message, unlock and mount, Vigil startup, the greeter and the desktop. Launch to greeter includes scripted unlock input on encrypted systems. The interval from login submission to desktop ends when Lumen, the dock and the shell have all reported ready, in any order. The EFI-to-kernel measurement includes the [250 ms boot menu window](installation.md#opening-the-boot-menu) and early kernel work. Aegis also supports the `bootprof` command-line option for individual kernel phases.

## Sunrise and the Alpenglow startup cue

On the x86-64 desktop, Limine gives Home or an arrow key a quiet quarter-second window to open the [boot menu](installation.md#opening-the-boot-menu). Firmware can still show its own logo before handoff. Only the default desktop entry requests `splash=sunrise`. The server, diagnostics, previous-kernel and recovery entries retain their own console behavior.

Aegis paints the first sky when the framebuffer becomes available. The root unlock prompt appears over the lake. After a successful mount the sun rises above the ridges. Small glints on the arc show activity while the desktop loads. The drawing stops when the display manager maps the framebuffer. VirtIO keeps the original display active until the first complete frame is ready.

Bastion and Lumen use the cached desktop artwork for a 1.6-second wave of light. Disabling desktop animations skips that effect. Signing in during the reveal works immediately. Bastion still covers the previous session before loading any lock-screen artwork.

On the first graphical launch Bastion starts `/bin/startup-chime`. The player decodes the first block in advance and waits for a cue from the first greeter frame, or Lumen's first presentation on automatic sign-in. It plays `/usr/share/startup.mp3` once. A missing audio device leaves the UI usable. Lock, resume and manual sign-in after logout stay silent. When Setup opens immediately, its audio worker lets the startup cue drain before starting The Far Shore.

Use a fresh disposable installation for the audiovisual check. The following command saves the actual guest framebuffer samples and separates the chime from Setup's music in the QEMU HDA recording.

```sh
python3 tools/test-installer.py desktop.iso --desktop --cpus 2 \
    --boot-sunrise --startup-chime --audio --captures build/dawn-check \
    --code /path/to/ovmf-code.fd --vars /path/to/ovmf-vars.fd
```

Repeat with `--encrypted` and a separate capture directory to include the unlock scene. For strict speed comparisons use the timing commands above without screenshots or audio recording.

## Building the preview

Use a locally built Aegis kernel with the filesystem read cache, sunrise framebuffer and updated HDA driver. The published kernel and component pins are unchanged. For source builds, `tools/build-desktop-packages.sh` applies [the boot changes for Glyph, Lumen and Bastion](v2-boot-components.patch) to temporary copies of the Stride sibling sources. Prebuilt component packages from earlier releases lack these changes. To run the component tests, apply the same patch from the parent of fresh `glyph`, `lumen` and `bastion` source trees at the revisions in `tools/alpha-sources.list`. Run Glyph's `test-brand` and the Lumen and Bastion host tests using the updated Glyph sources.
