# LoricaOS website review

The deployment repositories are separate from the OS. This directory
holds the editable handoff for [Community](community/index.html),
[Try in browser](community/try/index.html), [Enterprise](enterprise/index.html)
and the [manual](manual/index.md). No site is deployed by the OS build.
See [reviewed upstream revisions](../release-review.md#website-and-catalog-handoff).

## Run locally

From the LoricaOS root, with Bash, Python 3, `curl` and `shasum`:

```sh
mkdir -p build
bash docs/website/stage.sh build/site-review
python3 -m http.server 8000 --bind 127.0.0.1 --directory build/site-review/public
```

Open `/org/`, `/org/try/` or `/com/` on `http://127.0.0.1:8000`.
Use a **new destination** each time. Shared files are merged into each
standalone site at staging time. Serve only `public/`, not the OS checkout.
Links between domains intentionally use the public URLs; open each local
route directly to review unpublished changes.

To include `/docs/`, first install the exported manual's requirements
in a virtual environment and set `DOCS_SOURCE` to its absolute path:

```sh
set -eu
mkdir -p build/manual-base
curl -fsSL https://codeload.github.com/LoricaOS/docs/tar.gz/07895a44b66c53249161631167e0ac0a08e51110 \
  -o build/manual.tar.gz
tar -xzf build/manual.tar.gz -C build/manual-base --strip-components=1
python3 -m venv build/manual-env
. build/manual-env/bin/activate
python3 -m pip install -r build/manual-base/requirements.txt
DOCS_SOURCE="$PWD/build/manual-base" bash docs/website/stage.sh build/site-with-docs
```

The script applies only the `docs/` hunks of [the patch](../v2-public-sites.patch)
to a copy, reuses [Getting Started](../getting-started.md) and runs
`mkdocs build --strict`. It never needs a signing key, a Git checkout
of the manual, or the catalog.

## What goes where

Compare the stage's `org-landing-page/` and `com-landing-page/` with
the corresponding repository roots, and `docs/` with the exported manual.
Review the source changes only. Don't commit `_site/`, `public/`, a `site/`
build, or the emulator downloads. Keep the target repositories' own
workflows, domain files, licenses and Git configuration. The community
workflow still calls `bash tools/build-pages.sh`; the commercial page is
static. Pushing to `main` deploys Pages. **Review is not deployment.**

- `shared/` supplies the menu, CSS and brand assets. The wordmark is the
  reverse treatment of Lumen's `assets/logo.svg`; the badge, mountain
  wallpaper and app icons are derived from the local LoricaOS desktop
  artwork. Staging takes Lorica Sans and Lorica Mono directly from the
  [OS assets](../../assets/) for all three sites. Both are regular faces,
  not variable fonts. Confirm redistribution rights before deployment.
- The tour and gallery use `community/assets/preview-*.webp`: full
  1280×800 QEMU frames from the [Pass 10 desktop images](../v2-passes.md#local-preview-artifacts).
  Appearance and Calendar use Light; the other five use Dark. Both demo
  posters (`demo-2.0.0-alpha.1.webp` and `demo-1.6.2.webp`) are 1024×768
  captures from the corresponding browser VM. Getting Started shows
  the published 1.6.2 ISO in QEMU.
- The Community build embeds the shared and page-specific styles and small
  scripts in the generated HTML, including the VM frame. This avoids a
  partial layout when a cache returns an empty stylesheet with HTTP 200.
  Edit the original CSS and JS, not `_site/`. A zero-byte HTML response
  still requires investigation at the host or cache.
- `community/tools/build-pages.sh` verifies each upstream runtime asset,
  including both published ISOs. `RUNTIME_DIR` can point to an offline
  directory containing the original `v86_all.js`, `v86.wasm`, `seabios.bin`,
  `vgabios.bin`, `desktop-2.0.0-alpha.1.iso` and `desktop.iso` (1.6.2).
  Only the verified library prefix is
  served as `v86.js`: the combined upstream launcher assumes unrelated HTML.
  Revisit the boundary, output hash and `try/vm.js` API mapping together
  when updating that pinned bundle. Keep both upstream license files.

## Review checks

1. On desktop and narrow screens, navigate by keyboard. Open the mobile
   menu and dismiss with Escape. Change all four tour images, enlarge
   them and the three gallery images, check the preview labels and verify
   that focus returns on close.
2. Compare both ISO links, filenames, sizes, checksum file and release
   notes against the published tag. Check each Copy action against the
   displayed command. With JS disabled, direct images, downloads and the
   boot instructions must still work.
3. Open `/org/try/` (2.0.0 Alpha 1, about 43 MB) and
   `/org/try/?version=1.6.2` (1.6.2 “Stable”, about 49 MB). Switch versions
   with the arrow keys. Check the poster, size and release links. No VM
   assets should load before **Boot LoricaOS**, and only the selected ISO
   should load afterwards. For each version try cancelling during load,
   retrying a failed request, fullscreen, keyboard input (`Ctrl+Alt+T`,
   `pwd`, Enter → `/home/live`), `Shift+Esc`, Stop and a fresh boot.
   Check the browser console for errors.
4. Check the local manual's start page, search, keyboard navigation
   and Getting Started. Confirm commercial services remain proposals.
   Check domain availability and the contact mailbox with the operator
   before deployment. There is no production mail test in this review.
