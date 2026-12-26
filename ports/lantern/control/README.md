# Lantern WPE reference guest

This test runs the same `lantern-view` source in an x86-64 **Linux** QEMU
guest. A successful test proves WebKit can load and render the fixture
with these libraries. Native rendering on Aegis needs separate evidence.

## Run the control

From the LoricaOS v2 root, use the [engine build prerequisites](../engine/README.md),
`cpio` with newc support, `shasum` and `qemu-system-x86_64`.
Allow 2.5 GiB of guest RAM and about 1 GiB for the two boot archives.

```sh
runtime="$PWD/build/lantern/control-runtime"
python3 ports/lantern/engine/stage.py --linux-control "$runtime"
ports/lantern/control/build.sh "$runtime"
python3 ports/lantern/control/test.py
```

The stage step needs a fresh directory. The control build uses
`build/lantern/control` by default. Set `CONTROL_DIR` consistently for
the build, test and relay to use a different directory. The build fetches
a Debian installer kernel and the HTML and JavaScript from Example Domain.
All three must match [the recorded hashes](inputs.sha256). A changed page
or installer kernel needs review. For an offline control build, point
`CONTROL_CACHE` to a directory with verified `linux`, `index.html` and
`s.js` files. The engine has its own [Debian package cache](../engine/README.md).

The guest has no external network interface. BusyBox serves these two
page files on guest loopback. WPE loads them over HTTP as uid 1000, with
the normal WebKit process helpers and Mesa software rendering. A changed
frame hash warrants visual review. The pinned JavaScript draws a book
icon and adds translated paragraphs, so the exact frame check covers
script execution, CSS layout and multilingual text. A warning about
the missing accessibility bus can appear in this minimal guest.

## One-shot protocol

`run.sh` renders immediately. With `run.sh --relay`, wait for the serial
line `LANTERN READY`, send `LANTERN GET https://example.com/` followed by
LF, and expect `LANTERN REQUEST ACCEPTED`. The guest accepts only this
fixture. Its response is the [LANTERN1 frame](../view/README.md), gzip
compressed and base64 encoded between `BEGIN FRAME` and `END FRAME`.
Treat `RENDER FAILED`, a timeout or an incomplete frame as a failure.
Every request boots a fresh control guest with an empty output directory.

## Rendering supplied source

`run.sh --source` boots a separate `source.cpio` with an empty web root.
Use the same URL request. After `LANTERN REQUEST ACCEPTED`, send two
single-line base64 payloads, each terminated by LF. The first holds the
HTML, the second the external `s.js` file. Both must be nonempty and at
most 3,000 bytes before encoding. The guest prints each decoded SHA-256
and `LANTERN SOURCE RECEIVED`, then starts its loopback server and renders.
There is no bundled page in this archive. Both files use the loopback
origin, so this experiment does not preserve general website origin
semantics or support other subresources.

The test script includes an empty input check and a separate synthetic
test where the supplied script changes the entire viewport color. This
detects accidental rendering of cached content or HTML without the script.
