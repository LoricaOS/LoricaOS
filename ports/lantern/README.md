# Lantern on LoricaOS v2

Lantern is an experimental browser for the Stride desktop. Its native
mode runs WPE WebKit 2.54.6 in **one x86-64 LoricaOS guest**. Aegis starts
the WebKit view, WPENetworkProcess and WPEWebProcess. A private glibc
runtime supplies the [Debian engine and libraries](engine/README.md).
The desktop and the [Glyph window](shell/README.md) use musl.

## Try the browser

Build a graphical live desktop with automatic login at 1280×800. The runner
uses `build/desktop-isodir`, `build/limine`, matching Glyph and musl builds,
Python 3.11+, QEMU x86-64, xorriso and e2fsprogs. The guest uses two CPUs,
3 GiB RAM, an e1000 NIC and QEMU user networking. Prepare the
[private runtime with Mesa](engine/README.md) and set KERNEL to the stripped
ELF from the companion Aegis tree. It must include shared program breaks,
the anonymous mapping fixes and x86-64 `time(2)`.

Run from the v2 root in a new output directory.

```sh
make -C ports/lantern/shell
python3 ports/lantern/qa/run.py browser build/lantern/browser \
  --kernel "$KERNEL" --runtime build/lantern/wpe --exercise
python3 ports/lantern/qa/check_capture.py build/lantern/browser
python3 ports/lantern/qa/run.py browser build/lantern/preview \
  --live-media build/lantern/browser --show
```

Use **Ctrl+L**, type a hostname or HTTPS URL and press Enter. Click links,
type in forms, scroll or use Back, Forward and Reload. Ctrl+R also reloads.
[Ctrl+S or Save](shell/README.md#downloads-and-projects) saves a loaded
main document of up to 8 MiB to Downloads. Close the QEMU window to stop the preview. The guest disk runs in snapshot
mode. To choose a different initial page, replace `--exercise` on the first
command that builds media with `--url https://www.wikipedia.org/ --show`.
The preview records diagnostics in `vm.log` and makes no automated pass claim.

The shell Makefile takes `MUSL_CC` and `GLYPH` overrides. The runner accepts
`--build DIR` and `--cc PATH` for an external desktop build and static musl
compiler. Use a fresh directory on each invocation, including previews.

## Offline browser regression and soak

On x86-64 Linux without the cross compiler, export `CC=gcc LD=ld` before
staging the runtime and building the view. This works with GCC 14. Keep
using the desktop's musl compiler for the shell and QA broker. For a
read-only staged runtime, build the view separately and select it with
`--view`. The soak also requires Pillow and OpenSSL 3 on the host.

```sh
export CC=gcc LD=ld
runtime="$PWD/build/lantern/wpe"
view="$PWD/build/lantern/lantern-view"
SYSROOT="$runtime/sysroot" OUT="$view" sh ports/lantern/view/build.sh
make -C ports/lantern/shell
python3 -B ports/lantern/qa/test_soak.py
```

For a bundle staged before the Fontconfig change, make a separate runtime
copy and update its cache configuration. The launcher now gives Fontconfig
a writable directory under the temporary profile.

```sh
copy=$(mktemp -d)/wpe
cp -a "$runtime" "$copy"
install -m 0644 ports/lantern/engine/fonts.conf "$copy/bundle/lib/lantern/etc/fonts.conf"
runtime=$copy
```

Run the short regression or the longer soak on new media.

```sh
python3 -B ports/lantern/qa/run.py browser build/lantern/short \
  --kernel "$KERNEL" --runtime "$runtime" --view "$view" --soak
python3 -B ports/lantern/qa/run.py browser build/lantern/long \
  --kernel "$KERNEL" --runtime "$runtime" --view "$view" --soak --cycles 100
```

The default two cycles exercise 20 navigations and reloads, plus initial
launch and one relaunch. Each cycle follows links between atlas.test and
birch.test, uses Back and Forward, types into a form, reloads, maximizes
and restores, opens a 404, and navigates out of the error via Ctrl+L.
The first cycle also sends two real PS/2 wheel ticks each way on both
long pages. After Forward it checks typed input and repeats both directions
with the field focused. The header reports the DOM wheel direction and scroll position.
The test checks the direction indicator and tracks a color boundary in
the page from 320 px up by at least 24 px and back to 320 px.

Only the local soak and fault-recovery disks use the fixture names and a temporary test CA in
place of the public roots. QEMU restricts outbound networking and forwards
10.0.2.100:443 to the local [HTTPS responder](qa/fixture.py). The browser
still validates certificates and hostnames. Private keys stay in a temporary
host directory and are removed after the run. Always build fresh soak media.
The native development disk reserves an extra 256 MiB for workspace.

Inspect `results.json`, `vm.log`, `qemu.log`, `fixture.log` and the PNGs.
The runner keeps short-run captures, then updates `latest.png` during longer
runs. Navigation records index the one-based samples. Compare the first
`cross-site` record with later ones. `load_to_frame_ms` measures host time
between observing WebKit's load start and the shell's first presentation
for that document, polling serial every 50 ms. `trigger_to_frame_ms` also
includes delays before WebKit reports the start. Compare `web_exec_ms`
with `load_start_ms` to see how much startup happens before the load event.
The 404 ends at the
shell error instead. Each successful document must show its JS-painted
color in Lumen. For a baseline comparison, repeat with the original
`lantern-view` and the same `--ram` (3072 MiB by default, or 2048).
Scroll, process count, font cache and budget failures fail the run after
collection so an older view can still provide comparison data.

The broker reads guest MemFree before spawning, once per guest second,
and through 12 seconds after each launcher exit. The runner derives live
process counts and browser PIDs from Aegis spawn, exec and exit records.
Thread forks are excluded.
Missing samples, crashes, timeouts or leftover processes, locks or profiles
fail the test. After a site change the runner waits four more guest samples
and requires exactly one web process. Compare `web_before`, `web_settled`
and the PID log to distinguish a retained process from a new spare.
Loss above 64 MiB fails against the initial page at settlement, against
the end of cycle one continuously during steady use and against the
pre-launch baseline after each close. No process needs a new grant. Reading other processes' file
descriptor tables would require PROC_READ and is outside these measurements.

## Local crash and hang test

```sh
CC=gcc-14 LD=ld python3 -B ports/lantern/qa/run.py browser build/lantern/faults \
  --kernel "$KERNEL" --runtime "$runtime" --fault-recovery
```

Use a new output directory. This scenario builds a test view and web
process extension from the runtime sysroot. It accepts no `--view` override.
Only that disposable image uses the injection keys and forces fallback
snapshots. The test types and scrolls on Birch, stalls the web thread for
55 guest seconds, exits the web process and exits the view in separate
steps. During the stall it opens Editor and saves a document. It requires
a visible error, user Reload and the Birch page after each fault. Inspect
`{stall,web,view}-{detected,recovered}.png` and `stall-editor.png`. Ten
launch/close cycles check helper exits, profile cleanup and lock release.
The broker only spawns, waits and observes.

The shell watches startup, load and first paint for 120 seconds, and loss
of the view heartbeat for 45 seconds. The view checks for an unanswered
web thread probe or fallback snapshot after 30 seconds. Static content
does not have to repaint. Reload retries a failed page. If the view died,
Reload starts a fresh window and private profile at the last address.
Before relaunch the launcher checks for orphaned WPE helpers in `/proc`
for up to ten seconds. This is best effort when process status is hidden.
The launcher waits up
to ten seconds for the view after the interactive shell closes. The launcher
owns the lock and cleans up on normal exit. If it dies while the interactive
shell is connected, the shell can release that run's lock on supervisor EOF.
A populated profile may survive abrupt termination. Neither
Lantern nor the test broker forces a hung process to exit. A permanent
stall can outlive the window.

## Native browsing

* The [broker](qa/native.c) reads the initial address from the image.
  WebKit loads the actual HTTPS origin and its subresources. The browser
  image outside the two local scenarios includes no fixture or relay. It uses
  WebKit's normal TLS validation, the OS CA bundle and an ephemeral session.
  The [resolver](engine/nss_lorica.c) reads the guest's DHCP nameservers.
  It currently supports IPv4 and UDP DNS. Truncated replies fail.
* The [view](view/README.md) sends continuous CPU-rendered frames over an
  8 MiB shared buffer. A sequenced socket carries acknowledgments,
  navigation, errors, input and viewport generations. The shell copies a
  frame before returning ownership. Resizing, maximize, restore and snap
  update the WPE viewport and discard stale frames. A document number
  prevents delayed updates from keeping the previous page on screen.
  The interactive context uses the document viewer cache model and keeps history
  with the page cache disabled. Cross-site process swaps remain enabled.
  WPE 2.54.6 exposes no public switch for process prewarming. Spare or
  cached helpers can exceed the process and memory budgets, and new helpers
  can take several seconds to start under emulation.
* The shell supports US keyboard text, arrows and paired presses/releases.
  It has one resizable window, a 1,023-byte address limit and a 4,096-pixel
  per-axis viewport ceiling. The shared buffer limits practical viewports to
  8 MiB.
  There is no general input method, independent modifier tracking, download
  manager or multi-tab UI. JavaScript runs with the interpreter.
* The browser lives on **disposable development media** outside the
  installer and package catalog. Avoid personal accounts and sensitive
  data. The serial log can contain addresses. The Debian build's Linux
  Bubblewrap sandbox is disabled by the QA broker to select WebKit's
  [direct GLib launcher](https://github.com/WebKit/WebKit/blob/main/Source/WebKit/UIProcess/Launcher/glib/ProcessLauncherGLib.cpp).
  Aegis enforces the masked spawn ceiling across fork and exec. Ordinary
  file access remains available. Production use needs per-helper filesystem
  and resource isolation.
* The browser broker and launcher require the network grant to establish
  the ceiling. Among WebKit processes only WPENetworkProcess receives
  NET_SOCKET. The view checks its five baseline capabilities at startup.
  The shell and content helper also have baseline policies. Only the
  broker has CAP_DELEGATE in this tree.

## Verification

A headless browser run checks a successful HTTPS response, actual helper
PIDs, GIO TCP and TLS evidence in the networking process, a frame in the
shell and nonblank screen content. The default address is Example Domain.
`--exercise` also drives the address bar to the public HTTPBin form, types
LoricaOS without submitting, measures new glyphs and scrolling by comparing
pixels, uses Back and Forward, and closes the window.

Use `--recovery` instead of `--exercise` to visit the reserved
`lorica.invalid` name, verify a visible DNS error, then open and reload
Example.org in the same window. This checks that both recovered frames
match the original Example.com page including its script-added translations.
Both scenarios wait for the launcher and WebKit helpers to exit. They rely
on the live sites' availability, layout and default desktop mouse settings.
Captures and the serial log stay in the output directory.
`check_capture.py` tests rejection of altered evidence from an exercise run.

```sh
make -C ports/lantern/shell test
ports/lantern/view/test.sh
python3 ports/lantern/engine/test_network.py build/lantern/wpe
python3 ports/lantern/engine/test_dns.py
python3 ports/lantern/qa/test_live.py
```

## Snapshot regression tests

| Mode | Page source | Engine |
| --- | --- | --- |
| `native-live` | Guest curl and two pinned Example Domain resources | Aegis |
| `native` | Same two files on disk, NIC off | Aegis |
| `live` | LoricaOS fetches and forwards the two files | Linux control VM |
| `relay` | Offline control fixture | Linux control VM |

The one-shot native modes never grant Internet sockets to WebKit. Their
view checks both source hashes and serves the two resources under
`lantern://example.com/`. They require orderly process exits and a match
for all 246,400 interior screen pixels. The live snapshot test additionally
requires both guest HTTPS fetches. The optional [Linux control](control/README.md)
provides a reference for comparison.

For the offline test, put the original `index.html` and `s.js` from
[the manifest](control/inputs.sha256) in `build/lantern/site`.

```sh
python3 ports/lantern/qa/run.py native build/lantern/qa-offline \
  --kernel "$KERNEL" --runtime build/lantern/wpe --site build/lantern/site
python3 ports/lantern/qa/run.py native-live build/lantern/qa-native-live \
  --kernel "$KERNEL" --runtime build/lantern/wpe
```
