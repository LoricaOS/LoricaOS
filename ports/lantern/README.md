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

## Native browsing

* The [broker](qa/native.c) reads the initial address from the image.
  WebKit loads the actual HTTPS origin and its subresources. The browser
  image includes no site fixture, relay or fixed demo address. It uses
  WebKit's normal TLS validation, the OS CA bundle and an ephemeral session.
  The [resolver](engine/nss_lorica.c) reads the guest's DHCP nameservers.
  It currently supports IPv4 and UDP DNS. Truncated replies fail.
* The [view](view/README.md) sends continuous CPU-rendered frames over an
  8 MiB shared buffer. A sequenced socket carries acknowledgments,
  navigation, errors, input and viewport generations. The shell copies a
  frame before returning ownership. Resizing, maximize, restore and snap
  update the WPE viewport and discard stale frames. A document number
  prevents delayed updates from keeping the previous page on screen.
  Cross-site process startup can take several seconds under emulation.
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
