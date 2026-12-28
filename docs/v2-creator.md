# Forge · LoricaOS v2 development preview

Forge is an optional x86-64 image. It includes TinyCC, GNU Make, musl headers
and static libraries, the Glyph SDK and two editable C examples. The compiler,
linker and applications run inside LoricaOS. The live session is temporary.
Export your project or use an installed system to keep your work.

## Build a window inside the desktop

1. Press **Alt+Space**, type **New Project** and press Enter. From Editor,
   **Ctrl+Shift+N** opens the same wizard.
2. Name the project `horizon`. Choose **Glyph window** or **Console app**
   with the pointer or Left and Right. Press Enter to create
   `~/Projects/horizon/main.c` and `Makefile`. Existing projects are left alone.
3. Press **Ctrl+Shift+B** in Editor. Developer saves the current document,
   runs `make -B app` in its folder and runs `./app` only after a successful
   build. In the window example, click **Press me** or use Space. Esc exits
   the example. Console output appears in the build window.
4. Put a typo at the start of a line and build again. Click **Open main.c**
   to return to the original tab at the reported line. Repair it and rebuild.
   Diagnostics in other source files open a separate Editor window.
5. Open Terminal, change to the project folder and try `make` and `./app`
   directly. Use **Alt+1** and **Alt+2** for left and right tiles. **Alt+B**
   saves a named layout or enables reopening the last session after login.

## Editor and Terminal

| In Editor | Action |
| --- | --- |
| Ctrl+Shift+E | Browse the containing folder. Right enters a folder, Left goes up, Tab returns to the document. |
| Ctrl+Shift+F | Find literal, case-sensitive matches in the folder. Enter jumps to a result. |
| Ctrl+Shift+S | Split two documents. Click either side to edit. |
| Ctrl+Shift+G | Go to a line or a line and column, such as `12:3`. |

Editor highlights C, Python, shell, JSON and Markdown. It pairs brackets and
indents code. If another program changes a file on disk, use **Save As** to
keep your edits, or **Project → Reload from Disk** on a clean document.
Folder search uses unsaved text in open tabs. It skips hidden names and links
and stops at 256 matches, 12 levels, 8,192 directory visits or 16 MiB read.
Highlighting a language does not install a runtime for it.

| In Terminal | Action |
| --- | --- |
| Ctrl+Shift+N | Open a tab in the active shell's working folder. |
| Ctrl+Shift+S | Start a second shell beside the first. |
| Ctrl+Shift+E | Switch sides. |
| Ctrl+Shift+J or K | Move to the previous or next tab. |
| Ctrl+Shift+W | Close a pane. |

Each Terminal window supports four tabs with two shells each. Projects
restores folders, split layout and focus using fresh shells. Running programs,
command history and scrollback are outside the saved layout. See
[Desks and projects](v2-studio.md) for the desktop controls.

## Files, Archive and USB

* Shift-click selects a range. Ctrl-click toggles an item. Ctrl+Shift-click
  adds a range. Ctrl+A selects the current results.
* Copy, move, rename and Trash work on a group. Ctrl+R numbers files in
  display order, preserving extensions. Ctrl+Z reverses the last eligible
  action in this window. Reused names or changed files can prevent undo.
* **I** counts the selected items and their contents. **B** toggles the
  current folder as a favorite. Up to eight favorites persist per user.
* Use **Tools → Create ZIP**, **Create tar.gz** or **Extract Archive**.
  Open an archive to browse it. Drag one file into Files or select it and
  press Enter to save a copy in Downloads. The viewer handles 4,096 entries.
  Regular files and directories are supported. Archive stops at a conflict
  and leaves existing files untouched. Cancelling removes the incomplete
  output file. Earlier completed entries can remain.
* Press **U** in Files to list USB drives. Enter opens a mounted folder or
  requests a mount from Disk Utility. **E** requests eject. Confirm the
  action in Disk Utility and wait for success before unplugging.

The same archive engine works from Terminal. For example, from `~/Projects`

```sh
archive --quiet --create zip horizon.zip horizon
archive --list horizon.zip
archive --quiet --extract horizon.zip restored
archive --quiet --extract-one horizon.zip copy horizon/main.c
```

## Before installing

Choose **Hardware check** or press **H** at Setup's welcome screen. Inspect
the display, graphics mode, detected network adapter, physical drive count,
battery and audio route. Move the pointer, press keys and test each stereo
channel. Plug in headphones and refresh to check for an output change on
supported hardware. **S** saves a text report under `/tmp`. Copy it to a
persistent drive before restarting. Detection does not establish internet
connectivity, physical sound output or GPU performance.

Search Settings for **battery**. **Display and battery** has separate dim
and blank timers on battery and AC, a preview, Keep awake, one hour of charge
history and a time estimate after sustained discharge. With no battery
reading, the desktop uses AC timers. Blanking draws a black screen while the
computer keeps working. The first wake input is consumed. These controls
leave hardware backlight and system sleep settings alone.

## Build the optional image

Use a configured LoricaOS v2 x86-64 build environment with the desktop
dependencies, the matching Aegis development artifact and the pinned
component checkouts from [the alpha guide](alpha.md). The [package
builder](../tools/build-desktop-packages.sh) applies the boot, polish and
[workbench](v2-workbench.patch) patches to temporary trees. Keep the SDK
and all consumers from the same build. The image uses a private overlay
under `build/creator`. Release pins and catalog publication are unchanged.

```sh
# Set LOCAL_KERNEL to the absolute path of your matching stripped Aegis ELF.
# Set LOCAL_KERNEL_SHA256 to that build's verified digest.
export LOCAL_KERNEL LOCAL_KERNEL_SHA256
make build-musl
OUT="$PWD/build/creator/packages" COMPONENT_ROOT="$COMPONENT_ROOT" \
    bash tools/build-desktop-packages.sh x86_64 image
make creator-iso
ISO="$PWD/build/creator/desktop.iso"
```

[The dependency builder](../tools/build-creator-deps.sh) verifies source
archives for TinyCC a338258, GNU Make 4.4 and libarchive 3.8.5. It reuses
the installer's pinned zlib. Set `CREATOR_CACHE` to an absolute directory
with `tinycc.tar.gz`, `make.tar.gz` and `libarchive.tar.gz` for offline
builds. Set `CREATOR_DEPS` to reuse an already built dependency directory.
Cross builds can set `CREATOR_CC`, `CREATOR_SYSROOT`, `AR`, `NM`,
`RANLIB`, `STRIP_TOOL` and `HOSTCC`. The SDK files in this experimental
image are staged directly. They do not have a separate Herald package.

## Verification

Use Python 3.11+, QEMU, Pillow, mtools, e2fsprogs, xorriso and a FAT checker.
The reboot test takes OVMF code and variable template paths. These tests use
disposable guest storage. They never pass through a physical USB drive.

```sh
for test in creator forge-editor terminal-panes forge-files platform-desktop creator-export
do
    python3 "tools/test-$test.py" "$ISO" --captures "build/creator/check-$test" || exit 1
done
python3 tools/test-creator-reboot.py "$ISO" "$CODE" "$VARS" --captures build/creator/check-reboot
bash tools/test-setup-ui.sh
cc -Iuser/bin/archive tools/archive-test.c user/bin/archive/pack.c -larchive -o build/creator/archive-test
build/creator/archive-test
```

The last two commands need host libarchive headers and a matching library.
The archive test checks metadata, binary data, empty directories, duplicate
names, cancellation and collision handling. The USB test saves a unique comment
at the start of `main.c` in Editor. After eject, it checks the FAT32 image and
compares both a separate copy of the saved file and the ZIP member against
the comment followed by the exact ISO template. The archived Makefile must
still match the ISO byte for byte.
