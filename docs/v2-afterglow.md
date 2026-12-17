# Afterglow · LoricaOS v2 desktop preview

[Test record](v2-passes.md#afterglow) · [Application artwork](v2-afterglow.png) ·
[Build from matching sources](desktop-distribution.md#v2-rehearsal)

![The live desktop with Welcome open, captured in QEMU](afterglow/guide.jpg)

This is an **unsigned x86-64 development image** for a disposable VM.
It is not an update or a public release. Use test data only. The
screenshots are from the running system, not a web implementation.

## Try it

From the LoricaOS checkout containing the local build:

```sh
cd build/v2/afterglow/preview
sh run.sh check
sh run.sh live
```

The launcher verifies `SHA256SUMS` and runs QEMU with two virtual CPUs,
1536 MiB RAM, standard VGA, no disk and no network. The image is local
build output, **not included in a fresh checkout**. If moving to a
different machine, take the ISO, `SHA256SUMS` and `run.sh` together and
compare the digest to the [recorded hash](v2-passes.md#afterglow).

The live account is `live`, password `live`. Close QEMU to discard the
session. On macOS, use the Option key for Alt and turn off Zoom To Fit
to inspect text at guest resolution. Open the bell in the top bar for
the desktop guide. Press `Ctrl+Alt+L` to lock or `Ctrl+Alt+Q`, Tab,
Enter to sign out to [Bastion](afterglow/greeter.jpg).

## Make it yours

![Light appearance with wallpaper choices and window glass](afterglow/settings.jpg)

In **Settings → Appearance**, switch between [Dark](afterglow/desktop.jpg)
and [Light](afterglow/light-desktop.jpg). Afterglow uses two different
prints of the same landscape. **Choose picture** keeps a personal picture
in place across appearance changes. **Ridge** brings back the earlier
landscape. Solid, Slate and Accent remain separate wallpaper options.
Choose **Solid** under **Window glass** to turn off translucency.

**Desktop & Dock** controls motion and hover lift. Turning off motion
keeps the name and focus indicators but stops the artwork from moving.
The short mark is a running window, the long mark is the focused one,
and the hollow mark means minimized.

## Find and arrange windows

![Applications, opened from the dock](afterglow/applications.jpg)

Open **Applications** for the installed grid. Type an app name or bundle
ID to filter it. `Ctrl+U` clears the query. Press **Alt+Space** instead
to search open windows and apps together. An existing match comes before
a new launch. Choose **Windows** or press `Ctrl+W` **inside search** to
show only windows.

![Files and Editor previews in the window gallery](afterglow/windows.jpg)

| Action | Keyboard | Pointer |
| --- | --- | --- |
| Open Windows and highlight the next window | Alt+backtick | Overview → Windows |
| Pick a result | Arrows or Tab, then Enter | Click a card |
| Cancel | Esc | Click outside the overlay |
| Tile left or right | Alt+1 or Alt+2 | Drag the title to an edge |
| Toggle maximize | Alt+3 | Double-click the title |
| Restore a floating frame | Alt+0 (centers if already floating) | Drag a tiled window away from its edge |
| Minimize | Alt+M | Click the dash; restore from the dock or Windows |

**Why not Alt+Tab?** On the current PS/2 input path it sends the same
bytes as `Ctrl+Alt+I`, the live installer shortcut. Backtick avoids that
collision. The quick terminal still owns its Alt sequences.

For a custom size, drag the bottom-right grip on Files or Editor. The
outline reports the proposed client size. The app gets one resize request
on release. Fixed-size windows have no grip or maximize button. Dragging
off a title button before release cancels it.

## Work across apps

![Files in light mode with two tabs and a grid of folders](afterglow/light-tabs.jpg)

1. Open **Files**, create a `studio` folder with `Ctrl+N`, then duplicate
   the Home tab with `Ctrl+B`. Press `2` for grid, `Ctrl+F`, type `stud`
   and press Enter. Switch back with Tab: the first tab is still at Home.
   `1` returns to the list. `[` and `]` go back and forward. `Ctrl+W`
   closes a tab when more than one is open.
2. In `studio`, tile Files left with `Alt+1`. Press `Ctrl+E` to create
   `lake.txt`, then `Alt+2` in **Editor**. Type `blue lake` and `blue sky`
   on separate lines and save with `Ctrl+S`.
3. Press `Ctrl+F`, type `blue`, Tab, type `gold`, then `Ctrl+B` to replace
   all. Esc closes the bar. Undo once with `Ctrl+Z`: the original saved
   text is clean again. Redo with `Ctrl+Y` and save. Use `Ctrl+L` and
   `Ctrl+P` to move through literal matches.
4. Press `Ctrl+O`, then `Ctrl+F` in the [shared dialog](afterglow/chooser.jpg).
   Type `lake`, Enter to choose the match, Enter again to open it. Esc
   first leaves a filter. `Ctrl+G` goes Home **inside the chooser**;
   outside it, `Ctrl+G` in Editor opens Save As.
5. In Files, `Ctrl+T` opens **Terminal** in that folder. `cat lake.txt`
   should show `gold lake` and `gold sky`. Files refreshes on focus or
   `Ctrl+L`, not continuously while another app writes.

![Tiled Files and Editor, finding two matches before Replace All](afterglow/find.jpg)

### Limits

Files keeps up to four tabs. Filters search an existing listing of up
to 512 entries, not nested folders. Delete is still permanent after
confirmation; recursive operations are not transactions. Editor works
on one document per window, up to 512 KiB. Its undo history is bounded
to 256 operations and 2 MiB of history text. Draft checkpoints are
explicit (`Ctrl+D`), not autosave. The fonts do not cover all Unicode.

The preview includes four optional applications and simulated Settings
update states. There is no supported upgrade or rollback path. Don't
attach a physical drive or a VM disk containing anything you need.
The [remaining engineering work](v2-work-plan.md) and
[release hold](release-review.md) still apply.
