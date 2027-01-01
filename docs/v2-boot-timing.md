# Stride desktop boot measurements

For live images use the same QEMU machine as the installer. The clock
starts before launching QEMU and includes firmware, the interactive boot
window, all loader checks and the desktop. Each sample starts a fresh VM.

```sh
python3 tools/bench-boot.py desktop.iso -n 10 --require-panels --output live.json
python3 tools/bench-boot.py creator.iso -n 10 --require-panels --output forge.json
python3 tools/bench-boot.py server.iso -n 10 --server --output server.json
python3 tools/test-installer.py desktop.iso --desktop --bios --require-panels \
    --clean-shutdown --signin-boots 5 --boot-timings disk.json
```

The default acceleration is TCG with the max CPU model. Both tools also
accept `--accel kvm` to use the host CPU. The live test defaults to BIOS
and accepts `--uefi`. The installed test defaults to UEFI and accepts
`--bios` on [dual-firmware installs](installation.md). The server test waits
for both SSH and a console prompt. Earlier desktops lack the presentation
marker. Omit `--require-panels` for those images and compare their ready
time to `clients_ready` in a new live report. The stricter panel measurement
also waits for Lumen to present the shell and dock with their client frames.

On installed systems `greeter` and `panels` are raw times since launch.
`greeter_excluding_input` removes the interval from the unlock prompt to
submitting the passphrase. `painted_excluding_input` removes that interval
and the one from the greeter to submitting the account login. Both retain
all authentication work. `--clean-shutdown` checks guest S5 on every boot.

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

On the first graphical launch Bastion starts `/bin/startup-chime`. The player decodes the first block in advance and waits for a cue from the first greeter frame, or Lumen's first presentation on automatic sign-in. It plays `/usr/share/startup.mp3` once. A missing audio device leaves the UI usable. The desktop polish preview uses separate Alpenglow cues for manual sign-in, lock, unlock, confirmed sign-out, a saved screenshot and opening the Error Viewer. These cues skip playback when HDA is busy. When Setup opens immediately, its audio worker lets the startup cue drain before starting The Far Shore.

Use a fresh disposable installation for the audiovisual check. The following command saves the actual guest framebuffer samples and separates the chime from Setup's music in the QEMU HDA recording.

```sh
python3 tools/test-installer.py desktop.iso --desktop --cpus 2 \
    --boot-sunrise --startup-chime --audio --captures build/dawn-check \
    --code /path/to/ovmf-code.fd --vars /path/to/ovmf-vars.fd
```

Repeat with `--encrypted` and a separate capture directory to include the unlock scene. For strict speed comparisons use the timing commands above without screenshots or audio recording.

## Building the preview

The x86 source build applies [the boot speed changes](v2-boot-speed.patch)
after the workbench patch. The package builder uses temporary copies,
packs the two bundled wallpapers losslessly and links a pinned libdeflate
into Glyph. The [loader build](../tools/limine-x86/README.md) and
[installation format](installation.md#source-and-commit-boundary) are
versioned separately from the desktop. For local candidates use the
kernel and its matching `LOCAL_KERNEL_SHA256` as described in the README.

Use a locally built Aegis kernel with the filesystem read cache, sunrise framebuffer and updated HDA driver. The published kernel and component pins are unchanged. For source builds, `tools/build-desktop-packages.sh` applies [the boot changes for Glyph, Lumen and Bastion](v2-boot-components.patch) to temporary copies of the Stride sibling sources. Prebuilt component packages from earlier releases lack these changes. To run the component tests, apply the same patch from the parent of fresh `glyph`, `lumen` and `bastion` source trees at the revisions in `tools/alpha-sources.list`. Run Glyph's `test-brand` and the Lumen and Bastion host tests using the updated Glyph sources.

## Desktop polish preview

The source build also applies [the desktop updates](v2-desktop-polish.patch)
after the boot changes. For a manual build start with the eight pinned sibling
trees in one directory. Apply both patches there in order, including the tests.
Rebuild Glyph before building Lumen, Bastion, lumen-terminal, lumen-filemanager,
lumen-tunes, lumen-video and lumen-sysmon. Rebuild the remaining desktop apps with the
same SDK so the shared controls, text rendering and protocol header match.
Current source builds then apply the [workbench changes](v2-workbench.md),
which also use the Editor, Settings and Shell sibling trees. The image recipe stages
changes on temporary copies. Existing binary packages keep the behavior of
their original build.

For a manual build, follow the [boot speed changes](v2-boot-speed.patch)
with the [Lumen repaint patch](v2-lumen-repaint.patch). This carries
[Maestro’s split repaint](https://github.com/LoricaOS/lumen/pull/6) into the
preview without moving the alpha tags. After applying all five patches to
the sibling trees, run the host checks on Linux from their parent directory.
The desktop test checks both sides of the 64-row cutoff, a second update
inside the gap, and a glass window above it.

```sh
make -C lumen test GLYPH_SRC=../glyph BENCH_FONT=assets/LoricaSans-Regular.ttf
sh lumen/tools/bench-paint.sh lumen glyph
```

In QEMU use the graphical profile with two CPUs, 1536 MiB RAM, standard VGA
and Intel HDA. Boot once with the greeter and once with live autologin.
Compare against the same kernel and component revisions with just the boot
patch applied.

1. Open Files with Alt+Space, type 'file' and press Enter. Try Alt+3 twice,
   Alt+1, Alt+2, Alt+0 and Alt+M. Use the window switcher to restore it.
   Windows travel towards the dock center because the compositor has no
   per-icon position information. Turning animations off skips this motion.
2. Hover over the edges and corners, then open Pictures and press Y for
   Trash. Close it with Escape. Ctrl+T opens Terminal at the current folder.
3. Run 'ls /bin' and scroll both ways. Check the text cursor over the grid,
   drag the scrollbar and reverse direction during a wheel burst.
4. Press Print Screen after the boot cue ends. Verify a saved image, one
   short cue, a 100 ms flash and a preview that clears after about two
   seconds. With animations off only the flash is suppressed. The preview
   should remain visible without continuous repaints.

5. With Files closed, press Alt+Space and type 'files'. Ctrl+P pins the app
   to the desktop. Escape dismisses search. Click the icon to open Files.
   Up to six apps can be pinned. Close Files and repeat the same search
   and shortcut to unpin it. The list lives in ~/.config/aegis/desktop-pins.
6. Drag a folder over another in Files. Check that the highlight and footer
   agree on the destination. Release, then open the destination. Also try
   Copy, select a different folder, and choose Paste Into Folder.
7. Open /usr/share/startup.mp3 in Tunes. Press Print Screen during playback.
   Listen for both sounds. Video supports the same one-shot cue. Only one
   active player receives it, with no general cross-app mixing.

Run these checks against the live autologin image with fresh capture folders.
The last two commands require OVMF. Override --code and --vars to select
firmware paths if needed. Both create disposable virtual disks.

```sh
python3 tools/test-desktop-bundles.py desktop.iso --captures qa/apps
python3 tools/test-desktop-files.py desktop.iso --captures qa/files
python3 tools/test-desktop-audio.py desktop.iso --captures qa/audio
python3 tools/test-workspace.py desktop.iso --transfers --captures qa/workspace
python3 tools/test-installer.py desktop.iso --desktop --lifecycle --audio \
  --startup-chime --boot-sunrise --captures qa/install
python3 tools/test-recovery-menu.py desktop.iso --captures qa/recovery
```

The separate soak image must be built with the same SOAK_SECONDS value
passed to tools/test-soak.py via --seconds. The ordinary live image has no
stress workers. The soak checks painted windows, matching child exits,
clock advances, heartbeats and final worker results.
