# Stride · everyday apps (wave 2)

Apply [the patch](v2-stride-everyday.patch) once at the staged apps’ parent,
after `lumen-editor-pass145tabs`, `lumen-filemanager-pass145views` and
`lumen-filemanager-pass145ops`. Existing menus and shortcuts are unchanged.

## Verified

Diskless, offline x86-64 QEMU, **1280×800 dark** and **800×600 light**
(including 398 px tiles). Compared wave 1 with private ISOs rebuilt from
copies of its rootfs using patched executables.

| Try it | Result |
| --- | --- |
| Files: `Ctrl+D` on Pictures, then `Ctrl+F` | Folder error fits; count and keys replace stale feedback. Long notices wrap without moving Sort or Preview. |
| Trash a Home file, reopen Files, click Trash or press `Y` | Browse-only sidebar shortcut. Trash separates filename from folder and shows relevant keys. Restore still asks first. |
| Editor: find `sky`, Tab, replace all with `sea` (`Ctrl+B`) | With no matches, the hint points back to search instead of offering Replace. Review finds dirty background tabs and defaults to Cancel. |
| Run: `Ctrl+Alt+R`, type `cal` | Keys and buttons cycle Calculator and Calendar. Release outside cancels; `mana` still opens Files. |
| Calculator: `M` twice, `~` on zero | All 64 bits of −1 fit in the BIN conversion and selected readout. Keypad stays fixed. |
| Settings: search `shortcuts`, Enter twice | Guide now includes Run and Print Screen. Checked 12 pages, search, dismissal and theme reopen. Wave 1 `--light --pointer` also verified picture selection and live changes. |

Checks: clean `git apply --check --whitespace=error-all`, replay and source
comparison; five builds with Glyph 2.0.0; Calculator `tests/render.c`; Files
and Editor `make check` (Editor: `HOSTCC="cc -Wno-error=unused-result"` for
existing Glyph writes). `test-workspace.py --session` covered menus, tabs,
image/text inspector, sort and Terminal `diff` of saved and restored files.
Terminal needed no change. `test-settings.py --light --size 800x600` passed.

## Integration follow-up

- `test-desktop.py --session --glass light` passed Run, Files and Settings,
  then failed on **both** stock and patched Editor. The windows were
  pixel-identical: `(639,278)` hits the active line after the tab strip.
  The integrated check starts at `(639,304)` on plain paper instead;
  all twelve glass clients passed in both appearances.
- The no-clobber **Restore** action now uses the primary color instead of
  the destructive red used by **Delete**. Cancel remains the default.
- The [integrated workspace test](../tools/test-workspace.py) adds an
  opt-in `--transfers` pass for a restore conflict and cancellation in
  a disposable live home. This is not removable-media qualification.
