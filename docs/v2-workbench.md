# LoricaOS v2 desktop shortcuts

See [Desks and projects](v2-studio.md) for window layouts, search,
session restoration, captures, clipboard history and laptop controls.

In a regular app window, press **Ctrl+Shift+P** to search that app’s menu.
For example, in Files, type `go` and press Enter to open **Go to Folder**.
The palette puts commands starting with the query first, then other matching
labels, then commands in matching menus. Use Tab or the arrows to choose
and Escape to cancel. A change of window or menu dismisses the palette.

Open **Settings → Desktop & Dock → Keyboard shortcuts** for the desktop guide.
You can also search for `commands` in Settings.

## Top bar

Move the pointer straight to the top edge to click a menu title, the clock,
the bell or Quick Controls. The bar is 29 pixels tall with square upper
corners and a five-pixel gap above maximized windows. The desktop still
reserves 34 pixels in total.

## Switch windows

| Keys | Action |
| --- | --- |
| Alt+Tab | Hold Alt to preview recent windows. Tap Tab again to move on. Release Alt to switch. |
| Alt+Shift+Tab | Move in reverse through the same list. |
| Escape while holding Alt | Cancel the switch and leave focus where it was. |
| Alt+D | Show the desktop. Press again to restore the group, leaving previously minimized windows alone. |
| Alt+backtick | Leave the gallery open to search windows by title. |

If you reopen a hidden window individually, Alt+D leaves it alone.
Quick Terminal retains its own Alt keys when focused.

## Files

* **Ctrl+G** or a click on the current breadcrumb opens Go to Folder.
  Enter an absolute path, a relative path such as `../pictures`, or `~`.
  Ctrl+U clears the entry and Ctrl+V pastes a path. Failed navigation keeps
  the entry open for corrections. Symlinks are not followed. Direct typing
  accepts printable ASCII. Paste to enter UTF-8 names.
* **Ctrl+P** copies the selected path as text. With no selection it copies
  the folder path. **Edit → Copy Folder Path** always copies the folder.
  Ctrl+C still prepares the item for a file transfer.
* **Ctrl+Shift+B** reopens the last closed tab in this Files window, with
  its history and view. Files rereads the directory. If it is unavailable,
  you can retry. The closed tab is forgotten when you quit Files.

## Editor

| Keys | Action |
| --- | --- |
| Ctrl+Shift+G | Go to a line or a position such as `12:4`. The line and column in the footer also open this control. |
| Ctrl+Shift+K | Duplicate the selection or, with no selection, the current line. |
| Ctrl+Shift+J | Indent the current line or selected lines by one tab. |
| Ctrl+Shift+H | Remove up to one four-column indentation level. |

Line and column numbers start at one. Tabs advance to four-column stops.
A jump inside a tab or past the end of a line leaves the entry open for
correction. Indenting a block or duplicating text takes one undo step.

## Terminal and stsh

Press **Ctrl+Shift+F** to find text in Terminal output, including scrollback.
Use Up for the previous hit and Enter or Down for the next. Escape returns to
the previous view. Ctrl+F still goes to the shell. Search is case-sensitive
and matches printable ASCII within a displayed row.

**Ctrl+Shift+U** and **Ctrl+Shift+O** zoom this window in and out.
**View → Reset Zoom** resumes following Settings. Zoom uses the scalable
font, in two-pixel steps from 8 to 40 px. Changing the grid size updates
the PTY. Lines do not reflow. Narrowing can cut off text on the right, and
shrinking below the cursor can clip output that no longer fits.

Programs using DEC private mode 1049 now get an independent screen.
Try the following commands in stsh. The last one brings back the original
screen and its scrollback.

```sh
printf '%s %d\n' pass 1 pass 2
printf '\033[?1049h'
ls /bin
printf '\033[?1049l'
```

The stsh builtin implements `%s`, `%d`, `%b`, `%%`, format reuse and
backslash escapes. It does not implement width, precision or floating point.

## Build and verify

This is a source preview. Use the paired Aegis kernel and freshly built
desktop packages. In particular, Lumen opts the raw console into dedicated
Alt+Tab press and release events. Older kernels send the same bytes for
Alt+Tab and Ctrl+Alt+I, the installer shortcut. Use Alt+backtick on those
kernels. In the existing console protocol Ctrl+Alt and Ctrl+Shift can also
alias for letter commands. System shortcuts take precedence.

The [desktop package builder](../tools/build-desktop-packages.sh) stages
the [boot](v2-boot-components.patch), [desktop](v2-desktop-polish.patch)
and [workbench](v2-workbench.patch) changes on temporary copies of the
pinned sources. For host tests, apply the three patches in that order
from the parent of fresh sibling trees from `tools/alpha-sources.list`.
Include Glyph, Lumen, Bastion, Editor, Files, Settings, Shell, Terminal, Tunes,
Video and System Monitor. Rebuild the SDK and consumers together, and
rebuild stsh in the OS tree. Published tags and binary pins are unchanged.

Run [the guest checks](../tools/test-workbench.py) from the OS tree
against a fresh 1280×800 live ISO. Each invocation starts a diskless QEMU
guest with two CPUs and no network. The default run ends at the Setup
welcome screen to verify Ctrl+Alt+I. The non-PS/2 runs disable the i8042.
Use `--session` for images that require a manual live sign-in.

```sh
python3 tools/test-workbench.py "$ISO" --captures build/workbench-checks
python3 tools/test-workbench.py "$ISO" --only topbar --captures build/topbar-checks
python3 tools/test-workbench.py "$ISO" --keyboard usb --only windows
python3 tools/test-workbench.py "$ISO" --keyboard virtio --only windows
```
