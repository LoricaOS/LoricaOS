# Lantern desktop shell

Lantern opens a resizable Glyph window on the LoricaOS v2 desktop.
At 1× scale it starts with a 52-pixel toolbar above a 640×400 page.
WebKit lays out the page again at the new content size whenever the
window changes size. The toolbar keeps the display scale that Lumen
chose at startup, and the address field grows with the window.

## Browsing

Use the [native guest test](../README.md). The [guest broker](../qa/native.c)
sets `LANTERN_INTERACTIVE=1` and launches `/bin/lantern`, which starts
`lantern-shell` and [`lantern-view`](../view/README.md) together.

| Action | Control |
| --- | --- |
| Select the address | Click the address bar or press Ctrl+L |
| Open a page | Type a hostname or HTTPS URL and press Enter or click the arrow |
| Edit the address | Left, Right, Backspace, Ctrl+A to select all, Ctrl+U to clear |
| Leave the address unchanged | Escape or Tab |
| Navigate history | Back and Forward buttons |
| Reload | Refresh button or Ctrl+R |
| Interact with a page | Click, drag, turn the wheel or type into the focused control |
| Resize | Drag the lower-right corner |
| Maximize or restore | Double-click the title bar or click the maximize button |
| Tile | Drag the title bar to the left or right edge of the screen |

The address bar adds `https://` to a bare hostname. The URL must fit in
1,023 bytes including the scheme. Lumen currently delivers typed bytes
and arrow keys to this client. The shell maps US keyboard characters to
WebKit key events and pairs each press with a release. This interface
cannot represent held keys or independent modifier transitions.

## Presentation

The [launcher](launcher.c) passes both processes an 8 MiB shared pixel
buffer and a bidirectional control socket. `L_RESIZE` requests the full
content width and height in physical pixels. Both `L_RESIZE` and
`L_FRAME` carry a generation number so the shell can acknowledge and
discard an old frame even after a quick maximize and restore. For a
matching frame the shell copies the pixels before returning `L_ACK`, so
it can repaint the toolbar while WebKit prepares the next frame. A new
document number in `L_LOCATION.x`
discards the previous page even when WebKit finishes loading between
notifications. An error stays visible until the next location update.

The shell logs the first presentation of each document and every 60th
frame thereafter. For example, `[LANTERN] presented frame 1 document 2`
means the shell sent the second document's first frame to Lumen. The
first presentation at a new size also logs the viewport dimensions and
generation. A successful HTTP response alone does not establish that the
page appeared.

Without the interactive flag, the launcher and shell use the original
one-shot frame transport. `lantern-shell URL /absolute/test-frame` reads
a fixture directly.

## Build and test

From the LoricaOS v2 root, run

```sh
make -C ports/lantern/shell
make -C ports/lantern/shell test
```

The desktop build uses `MUSL_CC` and `GLYPH`. The tests use `HOST_CC`
with AddressSanitizer and UndefinedBehaviorSanitizer. They cover frame
transport, supervision and the browser event loop with a simulated
desktop and renderer. Resize cases include a drag in progress, rapid
changes, stale frames, toolbar hit testing and a 2× display. The
[guest run](../README.md) exercises WebKit and Lumen together.
