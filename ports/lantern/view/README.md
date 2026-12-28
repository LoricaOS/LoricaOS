# Lantern offscreen view

`lantern-view URL [width height]` is an x86-64 WPE WebKit 2.0 client.
Both modes use a headless WPEPlatform display and an ephemeral WebKit
network session. See the [runtime instructions](../engine/README.md)
to build the executable.

## Interactive browsing

On Aegis, the [test broker](../qa/native.c) selects
`LANTERN_INTERACTIVE=1`. The [launcher](../shell/launcher.c) supplies
inherited file descriptors in `LANTERN_CHANNEL` and `LANTERN_PIXELS`.
The view verifies its five expected capabilities before starting WebKit.
It accepts HTTPS navigation and uses WebKit’s ordinary TLS checks.
It never registers the QA URI scheme in this mode.

Mouse, wheel, keyboard and navigation events arrive on the
[control socket](../interactive.h). The view sends location, history
and loading changes back to the shell. `L_LOCATION.x` increments on
each WebKit load start, so the shell can discard the old document even
when a load starts and finishes between updates. A load failure reports
an error and keeps the failing address editable. An interactive window
owns its WebKit context. When the shell closes, the view disconnects the
input and rendering callbacks and gives GLib up to 750 ms to dispatch
WebKit's asynchronous close work. The QEMU tests check process exits
independently.

The viewport starts at 640×400. The shell sends `L_RESIZE` with the
content width, height and an increasing generation. The view combines
consecutive resizes and updates WPE before dispatching input in the new
coordinates. Each `L_FRAME` carries the dimensions and generation of its
tightly packed BGRA pixels in the shared 8 MiB mapping.

The shell can request the current document with `L_SAVE_PAGE`. The view checks
the navigation number and asks WebKit for the main resource asynchronously.
It only transfers a nonempty, successful HTTPS response within the 8 MiB
limit. The shell receives the file type and byte count in `L_DOCUMENT`, takes
ownership of the viewport bytes and returns `L_ACK` after writing them.
A negative byte count indicates an unavailable or oversized response and
does not transfer the viewport. The next paint refreshes the shared pixels.

Until the shell returns `L_ACK`, even for a superseded frame, the view
leaves the shared pixels untouched and keeps only the newest pending
render. When WPE supplies no compatible shared-memory buffer, the view
requests one asynchronous visible-region snapshot at a time. It drops
snapshots from earlier sizes or loads and limits idle snapshots to four
per second. It skips identical frames except for the first frame after
each navigation or resize.

## One-shot snapshots

Without the interactive flag, the view takes a single visible-region
WebKit snapshot. The default 640×400 viewport fits the Aegis ramfs
1 MiB file limit. The [control test](../control/README.md) can also
use this mode.

On success it exits with status 0 after atomically publishing
`/tmp/lantern.frame`. This file contains an 8-byte ASCII `LANTERN1`
signature, unsigned 32-bit little-endian width and height, then tightly
packed top-down BGRA8888 pixels. The view flattens premultiplied alpha
over white and discards any row padding. The format is shared with the
Lumen client. Use a single producer at a time.

On failure it exits nonzero, emits a diagnostic to stderr and attempts
to publish `/tmp/lantern.error`. The view clears both paths when it starts.
A launcher setting `LANTERN_LAUNCHED` can request cancellation by creating
`/tmp/lantern.cancel` while the event loop is running. The launcher owns
cleanup of the cancellation file. The 90-second deadline covers the
event loop. An external watchdog is still needed for startup hangs.

Run `ports/lantern/view/test.sh` for host tests of pixel conversion,
padding, truncation, size limits, packet delivery, frame ownership,
deduplication, reloads and resizing. These tests run independently of WebKit.

## One-shot QA on Aegis

The [Aegis test broker](../qa/native.c) supplies the native QA profile.
In this mode the view requires an exact capability check and a fixed
`lantern://example.com/` URL. It checks the two helpers and loads the
two original resources from the guest. The offline mode uses
`/lantern-site` and live mode uses `/tmp/lantern-site`. Missing files,
changed hashes or a missing script request fail the run. See the
[port guide](../README.md) for process isolation and scope.
