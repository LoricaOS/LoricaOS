# Lantern WPE runtime for x86-64

This is a binary compatibility experiment for LoricaOS v2. It pairs a
cross-built Lantern view with Debian's WPE WebKit 2.54.6, glibc 2.44 and
the WPEPlatform 2.0 headless API. The rest of the desktop keeps using
musl. The experiment lives outside the default build and package catalog.

## Reproduce the runtime

Run from the LoricaOS v2 root. The host needs Python 3.11+, curl, ar, tar
with xz support, GNU readelf and the x86_64-elf GCC/binutils toolchain.
The first run downloads about 133 MiB and needs roughly 1.2 GiB of space
including the cache and development headers.

```sh
out="$PWD/build/lantern/wpe"
python3 ports/lantern/engine/stage.py --mesa "$out"
SYSROOT="$out/sysroot" OUT="$out/lantern-view" sh ports/lantern/view/build.sh
python3 ports/lantern/engine/stage.py --mesa "$out" --check-view "$out/lantern-view"
```

Each build needs a new output directory. Use `--cache PATH` to share
downloads and `--offline` to require existing verified packages. By
default the cache is `debs/` beside the output directory. All .deb files
are checked against the SHA-256 values in the lock files. Only their
payloads are extracted. No host package installation is needed.

* `sysroot/` contains the development headers, startup objects, libraries
  and upstream copyright files. Keep it on the build host.
* `bundle/` is the guest filesystem overlay. The view executable is
  separate. The launcher's renderer environment selects the private
  libraries and fonts. WPE's helpers keep their compiled paths under
  `/usr/lib/x86_64-linux-gnu/` and their interpreter under `/lib64/`.
* `--mesa` stages the software EGL driver, including the dynamically
  loaded vendor library and DRI module. The headless control needs
  these even when painting on the CPU. Omitting this flag is useful
  for smaller loader tests.
* `--linux-control` implies `--mesa` and adds four Linux-only packages
  for the separate QEMU reference guest. Keep this overlay separate
  from the LoricaOS image.

The checker reads the view and guest ELF dependencies without running
target binaries on the host. It verifies interpreter and library paths,
the native DNS and TLS modules, and the CA bundle in the LoricaOS base
manifest. Process launch, DNS resolution, TLS and page rendering still
need guest tests. A frame from the Linux reference guest verifies engine
behavior there only.

## Native networking

The native overlay builds `libnss_lorica.so.2` for glibc and supplies
`hosts: files lorica` in `/etc/nsswitch.conf`. Glibc checks `/etc/hosts`
first. For other names the module reads the current DHCP nameservers
through `res_ninit`, sends IPv4 DNS queries over UDP and uses libresolv
to parse the results. This avoids the Linux-specific `IP_RECVERR` queue
that glibc's built-in DNS transport requires. The module follows CNAMEs
within a reply, returns the shortest TTL to the caller and keeps no cache.
It supports IPv4 A records only. Truncated UDP replies return a temporary
failure. Use a name absent from `/etc/hosts` to exercise DNS in a guest.

GIO discovers `libgiognutls.so` under
`/usr/lib/x86_64-linux-gnu/gio/modules`. GnuTLS uses the OS certificate
bundle at `/etc/ssl/certs/ca-certificates.crt`. The guest needs a working
wall clock, including the x86-64 `time` syscall, for certificate validity
checks.

Run the host tests after staging the native runtime. The DNS test needs
a host C compiler, libresolv and a loopback UDP socket. It uses a local
responder for deterministic answers and never contacts a public server.

```sh
python3 -B ports/lantern/engine/test_network.py "$out"
python3 ports/lantern/engine/test_dns.py
```

## Inputs

The manifests use Debian sid's amd64 package index from 26 December 2026
(02:10 UTC release, `Packages.xz` SHA-256
`654d73c20b3d23bc201aa669d0ea6042e7d450ddcd6982cd48403ee486d855df`).
The downloader tries Debian's archive snapshot if a package has rotated
off the mirror. For an engine upgrade, update the runtime and matching
headers together, check the compiled helper paths, then rerun both guest
tests with a fresh sysroot.

The overlay includes DejaVu and WenQuanYi Micro Hei for multilingual
pages. A filename mapping generated from shared-mime-info lets GIO
recognize local HTML and scripts without running the target distribution's
installation hooks. This overlay is intended for local tests. Distribution
would also need the applicable licenses, notices and source materials.
