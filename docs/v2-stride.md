# Stride · LoricaOS v2 desktop preview

Stride keeps [Afterglow's](v2-afterglow.md) artwork and glass. The focus
here is doing more work in each window while painting fewer pixels.
See [draw times and guest input latency](v2-stride-performance.md),
[memory measurements](v2-desktop-pressure.md) and the
[integration record](v2-passes.md#stride). The pictures below are
framebuffer captures from the integrated x86-64 preview.

## Try it

This is an **unsigned development build for a disposable VM**. It is not
an upgrade, a release or a bare-metal installation recommendation. Use
test data only. The local build directory is not part of a fresh checkout.

```sh
cd build/v2/stride/preview
sh run.sh check
sh run.sh live
```

The live account and password are both `live`. There is no attached disk
or network by default. Closing the VM discards this session, **including
Trash and drafts**. `sh run.sh setup` creates a new disposable virtual
disk; follow the adjacent README for the UEFI firmware and disk steps.
The previous Afterglow image is separate. To build from source use the
[v2 rehearsal](desktop-distribution.md#v2-rehearsal), not a mixture of
old published components and these clients.

## Inspect files without launching an app

![Files showing a thumbnail, a decoded image and its metadata](stride/image.jpg)

In Files press `2` for grid or `1` for list, then Space to show Preview.
Move with the arrow keys. PNG, JPEG and BMP files can show thumbnails;
[text files](stride/light-text.jpg) show the first 2 KiB of UTF-8.
The inspector follows the selected file. On narrow windows it takes the
place of the sidebar instead of covering the listing.

`S` cycles Name, Size, Type and Modified. `R` reverses the sort, keeping
folders first. `Ctrl+B` duplicates a tab, Tab switches tabs, and each tab
keeps its view and sort. When filtering, press Tab to return to browsing
without clearing the filter. Esc clears the filter before hiding Preview.
`Ctrl+L` refreshes after external edits.

Previews have bounds: one worker, no on-disk thumbnail cache, images
up to 8 MiB, 4096 pixels per side and 2,097,152 pixels total, and a
32 MiB decoder allocation budget. Folder filters cover up to 512 entries
of the current listing, not an index or recursive search.

### Copy, cancel and restore

- Long copies, moves and permanent deletions show items and bytes.
  Esc or Cancel stops at the next checkpoint, not inside a blocked
  system call. **Completed work can remain.** Check both locations;
  cancellation does not roll back a tree or undo permanent deletions.
- Copies never merge directories. Cancel skips a conflict. Pick another
  name to retry. Only copying a regular file onto another regular file
  offers Replace, with Cancel selected by default. Across devices a folder
  or symlink is copied and the source retained.
- `Ctrl+D` asks to move one eligible file to Trash. `Y` or the
  [Trash sidebar entry](stride/trash.jpg) opens the list. Enter reviews
  the selected item. Tab → Enter restores; Tab twice → Enter chooses
  **Restore as**. Restore never overwrites an occupied name.
- Trash is private to the user's home filesystem. This preview accepts
  owned single-link regular files in a safe home path, not directories,
  links, mounted media or special files. Unsupported moves do not silently
  delete the original. There is no timed purge, quota or empty-all action.
  `Ctrl+K` in Files is the **separate, permanent** delete command.

## Edit several documents

![Editor in light mode with two saved documents open](stride/light-saved-tabs.jpg)

`Ctrl+N` creates a tab. `Ctrl+O` or a drop from Files opens a document.
If it is already open here, Editor selects it without throwing away edits.
Use `Ctrl+T` / `Ctrl+U` for next / previous in the document, or click the
tab. Inside a text field `Ctrl+U` clears the field instead.

Each of the eight possible tabs has independent selection, scroll, search,
undo history, saved state and draft. The document limit is 512 KiB per tab;
history is bounded to 256 operations and 2 MiB of text per tab. `Ctrl+S`
saves, `Ctrl+G` opens Save As and `Ctrl+D` explicitly keeps a draft.
Editor also checkpoints dirty tabs after three seconds of inactivity.
Saving the original still takes an explicit save. A failed save keeps the edits.

`Ctrl+W` closes only the current tab. `Ctrl+Q` or a window close reviews
all modified tabs. A [background document](stride/review.jpg) cannot be
hidden by a clean foreground tab during sign-out. Enter cancels by default.
Saves take effect immediately; discards wait until review is complete.

## Use the desktop from the keyboard

See [the workbench shortcuts](v2-workbench.md) for the app command palette,
Alt+Tab, Show Desktop and the latest Files, Editor and Terminal controls.

![A keyboard-driven move with live dimensions and instructions](stride/move-preview.jpg)

| Keys | What happens |
| --- | --- |
| `Alt+/` | Open System. Right reaches the [active app's menus](stride/editor-menu.jpg); Left reaches Quick Controls. Up/Down select, Enter activates, Esc cancels. |
| `Alt+N` / `Alt+P` | Next / previous visible window. |
| `Alt+G` / `Alt+R` | Move / resize with arrows. Tab changes mode, Space toggles one-pixel steps, Enter applies, Esc cancels. |
| `Alt+1` / `Alt+2` / `Alt+3` / `Alt+0` | Tile left / right, toggle maximize, restore or center. |
| `Ctrl+Alt+R` | Open Run. Type `cal` and use the arrows to choose Calculator or Calendar. |
| `Alt+Space` | Search applications, windows, settings and home folders or calculate. |
| `Alt+J` / `Alt+B` | Manage [desks and projects](v2-studio.md) or reopen a session. |
| `Alt+S` / `Alt+V` | Capture the screen or search clipboard history. |

In Settings search for `shortcuts` and press Enter twice to open the
[keyboard guide](stride/settings-shortcuts.jpg). Search for `monitor`
to reach System Monitor. Windows lift into place and focus changes get
a brief underline. Turn off animations in Desktop & Dock to skip motion.
Adaptive windows use the available screen size at creation; this isn't
dynamic per-monitor DPI or a claim that every app scales identically.

## App-by-app review

The [everyday review](v2-stride-everyday.md) covers Files, Editor, Run,
Calculator and Settings. The [catalog review](v2-stride-catalog.md)
records Calendar, Images, Video, Tunes, System Monitor, Network Manager,
IPv4 Preferences, Disk Utility, Setup, Feeds and the three optional
games. For Terminal, both PTYs, menus, the launcher, the dock and
sign-in, see the [integrated checks and exclusions](v2-passes.md#stride).
The review used representative states, not every combination of devices,
permissions, display sizes and secondary screens.
