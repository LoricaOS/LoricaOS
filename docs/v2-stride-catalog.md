# Stride catalog review — wave 2

These are interactive QEMU checks of the x86_64 preview on `fishbowl`, **not**
evidence of an installed system or of a release build. Each boot used one
read-only CD, no data drive and `-nic none`. Input came through QEMU's keyboard
and pointer monitor commands. Checks combined serial events with visual
inspection of framebuffer captures, including native-size crops of small
controls.

## Image key

SHA-256 prefixes identify the `wave1` images. **D** = 1280×800 dark live
(`a56ed2c6b2af`), **M** = manual sign-in at the same size (`6b292b3f2fda`),
**L** = 1280×800 light (`293dc3cac2f2`), **C** = 800×600 light
(`d0c10e75dfd1`), **H** = 1920×1080 dark (`50288b079849`).
Optional apps were already present; no package operations were needed.

| App | Preview | Interaction and evidence |
| --- | --- | --- |
| Calendar | D L M | Saved a note starting with `Q`, changed dates, cancelled the unsaved-changes dialog with Enter, reverted and reopened (`notes=1`). Checked a long note, Today, pointer month navigation and Keep Draft. Successful checkpoints appeared in error red. |
| Images | D L C | Idle and Ctrl+O/cancel; opened `/etc/banner` as unsupported input, then opened `/apps/calendar/icon.png` in the same window. Inspected fit, rotation (`128×128`) and actual size. |
| Video | D L C | Idle, open dialog and cancel. Opening `/etc/banner` twice (Retry) reported unsupported input; a missing name produced an inline chooser error. |
| Tunes | D L C | Idle, open dialog, cancel, unsupported file, retry and missing-file feedback. The short window retained the chooser actions. |
| System Monitor | D M C H | Paused/resumed, filtered to zero rows, switched to Services, found `dock`, copied details, returned to Processes. On M, selected Calculator, opened End Process and used the default Cancel. Dragged the monitor into a left tile: the virtual-size hint ended in “physical R…”. |
| Network Manager | D C | No-interface summary, empty Wi-Fi panel, disabled Configure, Ctrl+C acknowledgement and Tab focus. No link, radio or profile actions. |
| IPv4 Preferences | D C | Launched independently; serial `ready adapter=0`. Inspected the no-adapter message and keyboard focus on Retry, then closed. |
| Disk Utility | D C H | Inspected the locked window and focus traversal. Empty input on C produced no visible explanation: the old status line started at 449 in a 438-high client. H showed the error far below the field. Only `ready=0`. |
| Setup | D C | Inspected welcome, empty-password feedback and Cancel (`screen=1`, `cancelled`). No credentials submitted. |
| Feeds | D L C H | Refresh reported `offline`; removal confirmation cancelled. Add had only a bare caret and no pointer actions. A bad URL cleared the field and reported “full or dupe”. At H the window grew while text and controls stayed at 1×. |
| 2048 | D L | Four directions and undo (`[2048] undo`); checked board, score and controls. |
| Snake | D L | Started, turned and paused (`playing`, `paused`); inspected pause overlay. |
| Minesweeper | D L | Flagged, unflagged and revealed a cell; positive `revealed` count and visible cleared cells. |

## Changes and retest

`v2-stride-catalog.patch` applies from the parent of the staged `lumen-*`
directories, after the other client patches. The strict check
(`git apply --check --whitespace=error`) and application succeeded against
fresh copies of the staged sources. Built `component.elf` for Calendar,
Feeds and System Monitor with the local Glyph 2.0.0 SDK, and
`disk-utility.elf` with the in-tree
libraries. No packages, version pins or registration files changed.

For the retest, substituted only these four binaries in disposable copies of
the D, C and H root filesystems, compared the embedded bytes, ran `e2fsck -fn`
and rebuilt boot media with the preview recipe. These were local UI probes,
not package-integrity tests. First probes: D `dbbd7d2989cd`,
C `951c38852ccf`, H `5edb53a4ae63`. After a Feeds-only contrast adjustment:
D `f3dc0494b173`, C `4c321301e27d`, H `5da6a8e52ed7`. Calendar and System
Monitor rebuilt byte-identically; the same Disk Utility binary was reused.

| Changed UI | Result on rebuilt media |
| --- | --- |
| Calendar | D: navigated back three months by pointer, typed a note and used Ctrl+D. “Draft kept · Not saved” used the accent rather than error red; Revert and Save remained available. |
| Feeds | D: clicked Add feed, submitted invalid text, corrected it in place and clicked Cancel. C/H: checked scaled panes, offline state, removal cancellation, invalid input, Ctrl+U, Tab and Enter on Cancel. Invalid text stayed visible; the error cleared on edit. A host render of 12 articles from `sample-feed.xml` also checked the selected date, unread marker and scrollbars at all three sizes without fetching anything. |
| System Monitor | D: repeated the cancel-only confirmation and left snap. The hint fit without ellipsis; zero matches explained how to clear the filter. C: checked the protected-row hint, pause, search, services and copy. |
| Disk Utility | C: empty input now marks the field and places the explanation directly below it. For the inaccessible pages, a separate host-only render harness used six invented rows, checked control bounds and hit tests in both themes at 768×438, 768×504 and 1152×756, and captured Overview, Health, Tools and confirmation. It did not invoke any action. |

The System Monitor host `make test` passed. Calendar `make check` passed
with `HOSTCC='cc -Wno-error=unused-result'`; the unmodified host invocation
stopped at existing ignored `write` results in Glyph's `lumen_client.c`.

On the first C probe, `tools/test-catalog.py` passed (Calendar workflow and
media open/cancel). The stock `tools/test-monitor.py` **did not pass**:
its two Right presses on Settings → System opened Update preview
(`simulation: Pending`) instead of System Monitor. The preview adds a
focusable button before Monitor. Repeating with one additional Right press
in the input driver passed the remaining workflow, including the pause
pixel check, cancel-only confirmation and clipboard. For integration,
Monitor became a named Settings search result. The revised
[monitor test](../tools/test-monitor.py) exercised that control rather
than relying on a fixed focus order, and passed on the manual-login image.

## Playback probe

The preview did not contain `/usr/share/startup.mp3`. A separate copy of D
(`3d3d8e72fb96`) added that MP3 from the desktop skeleton and a generated
5-second H.264/AVI color-card clip, without changing any client binaries.
With emulated HDA routed to a scratch WAV file, Tunes played 8,640 ms and
produced nonzero PCM. Video presented 50 frames with zero drops and last
PTS 4,900 ms. For both, checked playback, completion, replay and Stop
visually and in serial. No physical audio output, AV sync or broader codec
suite was tested.

## Boundaries

The individual app probes did not cover an admin session, installer steps after welcome, guest data drive
operations, process termination, online fetch, Wi-Fi association, adapter configuration,
service fault injection, installation or package lifecycle checks. See
the [integrated image record](v2-passes.md#stride) for separate install
tests. The games were not modified. During integration Glyph made Open
the primary failure action in Video and Tunes, kept Retry as a secondary
action, hid the redundant restart button on failure and centered the
Images toolbar vertically. On the final live image all three clients
rejected an unsupported file, reopened the chooser and closed; both
players also retried the failed input.
