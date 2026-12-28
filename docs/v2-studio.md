# LoricaOS v2 • Desks and projects

In Files, go to a folder and choose **Go → Open Folder as Project**. Files
and a new Terminal open side by side on a free desk. Change directories in
Terminal or open documents in Editor. Press **Alt+B**, type a new project
name and press Enter to save the layout. Later, select its name in Alt+B
and press Enter to reopen it on an empty desk.

The system menu also opens **Projects**, **Desks**, **Capture** and
**Clipboard**. See [desktop shortcuts](v2-workbench.md) for the app command
palette, window switching and individual app controls.

## Desks and tiling

| Control | Effect |
| --- | --- |
| Alt+J | Show four desktop previews. Choose with 1–4, arrows or Tab. Click or press Enter to switch. |
| R in Desks | Enter a new name and press Enter. Names use up to 31 printable ASCII characters. |
| M in Desks | Send the focused window to the selected desk. |
| Alt+1, Alt+2, Alt+3, Alt+0 | Tile left or right, toggle maximize, restore the floating frame or center it. |
| Alt+4 through Alt+7 | Tile top left, top right, bottom left or bottom right. Dragging to a corner also works. |
| Alt+8, Alt+9 | Move this desk's split between one third, one half and two thirds. |
| Alt+H | Fill the adjacent tile with the suggested floating window. |
| Alt+D | Show or restore this desk's windows. |

Alt+Tab stays on the current desk. Window positions are remembered for
supported apps during the session. Turn animations off in Desktop & Dock
to skip the slide when switching desks.

## Search

Press **Alt+Space** to find apps, windows, settings pages and home-folder
entries. A matching window on another desk shows that desk's name. Try
`wallpaper`, a document name or `12*(4+3)`. Enter opens the selected result
or copies a calculated answer. Ctrl+O reveals a selected file in Files.
Use a leading equals sign for a calculation, including a single number.

File and folder name search starts after two characters. Lumen visits
up to 40 entries per pass while search is open. It skips hidden names and
symbolic links. The scan stops at 12 directory levels, 8,192 entries or
40 additional results. It does not maintain a background index.

## Projects and recovery

Alt+B keeps up to eight named projects per user. Type a new name to save
the current desk. With an existing project selected, Ctrl+S replaces it
with the current layout and Ctrl+D twice forgets it. Forgetting a layout
leaves all documents in place.

**Reopen at login** is off by default. Enable it in Alt+B to save all
four desks during a clean sign-out, restart or shutdown. If saving fails,
the desktop stays open so you can retry or turn off reopening. Sessions
and layouts belong to the signed-in user under `~/.config/aegis/`.
Use an installed system for persistence across boots. A live CD's changes
last only while that guest remains running.

- Files reports up to four folder tabs. Editor reports up to eight named
  documents. The selected tab opens last.
- Terminal starts a fresh shell in its last reported directory. A running
  job, command or scrollback is never replayed. The built-in quick terminal
  is temporary.
- Interactive [Lantern](../ports/lantern/shell/README.md) can reopen an
  HTTPS address up to 255 bytes when that optional app is present.
  It is separate from the regular desktop ISO.
- Missing documents are skipped with a warning. Layouts retain each
  supported window's frame, desk and minimized state.
- Editor checkpoints changed tabs after three seconds of inactivity.
  Recovery offers a draft without overwriting the original. Ctrl+D still
  keeps a draft immediately. Calendar uses explicit checkpoints.
  See [recovery behavior](v2-sessions.md) for conflicts and failed saves.

## Capture and clipboard

Press **Print Screen** or **Alt+S**. Choose F for the full screen, W for
a window or R to drag a region. Click a window to select it. P toggles
the pointer, M enables drawing rectangular highlights and U undoes one.
Tab moves the toolbar out of the way. Esc cancels.

Enter saves a PNG in `~/Pictures/screenshots`. C saves it and copies the
file for pasting in Files. O saves and reveals it. The preview and history
use the saved file, so keep the PNG if you want to paste it again.

**Alt+V** searches the last 20 clipboard entries. Type part of a text
snippet, a filename or `image`. Ctrl+P toggles a pin, up to eight pins.
Ctrl+D removes an unpinned entry. Enter puts the selection back on the
clipboard. Paste it in the destination app. Recalling a cut file makes
a copy. History and pins last for this session.

## Notifications and laptop controls

The bell keeps up to 16 recent activities, with four per page. Open a
completed transfer or capture to reveal its destination. Transfers show
items and bytes as Files discovers the tree. Do Not Disturb suppresses
banners while keeping entries available. The shell gives low-charge
warnings at 20%, 10% and 5% while discharging. Plugging in or recovering
to at least 25% rearms the warnings.

On media with interactive Lantern, Save or Ctrl+S writes the loaded HTTPS
main response to Downloads and reports completion. The limit is 8 MiB.
This saves a single response without downloading linked assets.

| Shortcut | Effect |
| --- | --- |
| Alt+F1 | Mute or restore the last nonzero playback volume. |
| Alt+F2, Alt+F3 | Lower or raise the playback level by five points. |
| Alt+F5, Alt+F6 | Dim or brighten the composed desktop. This leaves the physical backlight unchanged. |
| Alt+F8 | Pause or resume Tunes or Video. P works inside the player. Already queued audio can drain briefly. |

These shortcuts provide fallbacks for media keys exposed by the input
driver. On supported HDA codecs, Aegis checks jack presence and changes
between speakers and headphones after stable readings.

## Build and check

The preview applies [the component changes](v2-workbench.patch) after the
boot and desktop polish patches during [package staging](../tools/build-desktop-packages.sh).
Use the matching Aegis development kernel for media keys and jack changes.
A stock release artifact can predate these changes.

Use Python 3.11 or newer with QEMU, a local autologin desktop ISO and new
capture directories. The first three commands use diskless guests.
The last two create and remove temporary UEFI installations. They need
EDK2 firmware paths and the e2fsprogs utilities on PATH.

```sh
python3 tools/test-studio.py "$ISO" --captures build/studio
python3 tools/test-project-resume.py "$ISO" --captures build/resume
python3 tools/test-project-resume.py "$ISO" --checkpoint --captures build/checkpoint
python3 tools/test-studio-reboot.py "$ISO" "$CODE" "$VARS" --captures build/reboot
python3 tools/test-draft-recovery.py "$ISO" --code "$CODE" --vars "$VARS" --captures build/recovery
```

The recovery test stops the guest after synchronizing its filesystem.
A sudden power loss during a write is outside that test.
