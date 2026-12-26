# Release review · hold

**No v2 release is approved.** The [public walkthrough](getting-started.md)
is for 1.6.2. The [preview walkthrough](v2-release.md) describes a local
1.7.0 development build. Neither a tag, a green build job, nor matching
download hashes make a preview a distribution. See [Pass 11](v2-passes.md#11--release-preparation)
and the separate [v2 build rehearsal](desktop-distribution.md#v2-rehearsal).

## Before asking for approval

1. **Choose the set.** Start with x86-64 desktop and server in QEMU.
   Leave other targets out of the download matrix unless independently
   qualified. Choose a new version and tag, not an existing slot. Record
   the exact source revisions, release assets, build host and log.
2. **Build cleanly.** Coordinate reviewed kernel, SDK, compositor, login,
   panel and app releases. Use the published ELF hash, not a local kernel.
   Make new package versions for changed bytes. Regenerate and review the
   lock and the signed catalog. Rebuild from clean Linux inputs with no
   local overrides, test anchors or fixtures. CI now keeps the committed
   public point, but its artifacts are not approved downloads. Do not rebuild the archives between
   ISO assembly and catalog staging.
3. **Check the actual files** as below. Test the live and installed versions,
   menu handoff, sign-in, lock, saved work, cold restart, updates, recovery
   refusal and rollback. Repeat [lifecycle tests](installation.md#repeatable-tests)
   and [desktop/catalog tests](desktop-distribution.md) for the intended
   login mode. Repeat benchmarks, keyboard and contrast checks. Record
   regressions and hardware exclusions next to the downloads.
4. **Rehearse delivery and rollback.** Test a separately staged signed tree,
   not a source snapshot or CI upload. From two networks, check the configured
   `Release`, `Release.sig`, every advertised architecture's `Packages` and
   **all** indexed downloads including optional apps. Exercise a real guest
   sync and install with its shipped trust anchor. Rehearse restoring the
   last complete signed tree. Don't use the current remove-then-copy publisher
   for an atomic switch.
5. **Check what people see.** Update docs, filenames, direct links, byte counts,
   checksums, screenshots and platform claims together from the final build.
   Keep the browser demo explicitly on 1.6.2 unless separately tested for
   transferred bytes, cold boot, keyboard input, stop and restart. Obtain the
   [outside tester's report](v2-release.md#independent-walkthrough-still-required).
6. **Record authorization.** Fill the table below before switching any public
   pointers. Approval must identify the exact version, digests and targets.
   Re-download and recheck the public files before announcing availability.

## Compare distribution media to a staged catalog

Use a separate, reviewed checkout of the proposed release, **not** a CI
workspace that has replaced the public key. Requires Python 3.11+, `xorriso`,
`debugfs` (e2fsprogs), `mtype` (mtools) and OpenSSL. Set `stage` to the
directory containing the versioned ISOs, a reviewed GNU-format checksum list
and a local `herald/` copy containing `dists/` and `pool/`. No private key,
network, mount or write to the inputs is needed.

```sh
set -eu
stage=/path/to/reviewed-stage
v=$(cat VERSION)
python3 tools/check-release.py \
  --desktop "$stage/loricaos-desktop-$v.iso" \
  --server "$stage/loricaos-server-$v.iso" \
  --sums "$stage/SHA256SUMS-$v.txt" --catalog "$stage/herald" \
  --sdk "$stage/glyph-$(cat GLYPH_VERSION).tar.gz" \
  --manifest "$stage/release-$v.json"
python3 tools/desktop-cohort.py --check-protocol  # separate, authenticated gh
```

The [media check](../tools/check-release.py) verifies the selected filenames
and digests, boot ELF pin, both padded EFI slots and expanded install-template
digest. It reads the live and factory roots separately: version markers,
update ELF, Herald sources, public point in the client, protected database
and desktop payload fingerprints. It verifies the signed Release using the
**OS** public point, the configured x86-64 index and the default desktop and
system archives, including the meta-package dependencies and update bytes.
Supply the exact SDK used by the builders. On success the new JSON file
records the media, kernel, SDK, protocol header, archive and payload hashes.
The separate [unsigned rehearsal](v2-pass12-rehearsal.json) cannot substitute
for a `signed-catalog` report. `build_pins` records source lock values for
coreutils and Limine, not hashes measured inside the ISOs. A matching header
does not prove which static libraries were used; retain the builder logs.
`python3 tools/test-release.py` exercises a disposable matching pair and
negative cases. The test images are synthetic, not bootable releases.

This is a consistency check, **not** authentication of the supplied checksum
list, proof that a client enforces signatures, verification of every file on
disk or a check of the running service. It does not cover optional packages,
other architectures, bootability, upgrade safety or website content. Obtain
trusted hashes independently; don't generate new hashes to silence a failure.

## Website and catalog handoff

The four repositories aren't attached to the OS project. The
[website pass](website/README.md) replaces the old landing-page patch
with editable source, shared artwork and a staging script. The remaining
[review patch](v2-public-sites.patch) covers the manual and catalog only.
Review against these exact revisions:

| Repository | Base | Proposed change |
| --- | --- | --- |
| [docs](https://github.com/LoricaOS/docs/tree/07895a44b66c53249161631167e0ac0a08e51110) | `07895a4` | Use the public guide verbatim; distinguish build targets and unverified downloads. |
| [org-landing-page](https://github.com/LoricaOS/org-landing-page/tree/a9dfeb4e4eaad9efcd28bd6487ba3fcb4ce8cca1) | `a9dfeb4` | [Community](website/community/index.html), [browser demo](website/community/try/index.html), desktop tour and versioned ISO downloads. |
| [com-landing-page](https://github.com/LoricaOS/com-landing-page/tree/d697e6df94f1d0124ce026768dadcb89898ae7e8) | `d697e6d` | [Design partner invitation](website/enterprise/index.html), not a paid product launch. |
| [herald-repo](https://github.com/LoricaOS/herald-repo/tree/e5fbad24aa3543b96bc0038a8e6a2b0d847dbab2) | `e5fbad2` | Add an operator checklist, not new signed metadata or a change to the publisher. |

Use the [staging instructions](website/README.md) for all three sites.
The builder applies the manual changes and copies the public guide, not the
preview instructions. Stage the catalog checklist separately: from the
parent of a clean `herald-repo` source export, outside any Git checkout,
set `os` to the absolute LoricaOS source directory and run:

```sh
set -eu
git apply --no-index --check --include='herald-repo/*' "$os/docs/v2-public-sites.patch"
git apply --no-index --include='herald-repo/*' "$os/docs/v2-public-sites.patch"
```

This adds `RELEASE.md` only. Do not publish the historical tree or change
the OS trust anchor.

## Sign-off and rollback

| Required record | Status |
| --- | --- |
| Version, frozen media, catalog and site revisions | Not selected |
| Independent tester and report | Not assigned |
| Signing operator and publisher | Not confirmed |
| Named rollback owner with restore access and rehearsal evidence | Not confirmed |
| Explicit release approval for that exact set | Not requested or granted |

The rollback owner must stop promotion on a digest, signature, boot,
data-loss or delivery failure. Withdraw affected links and notices; restore
the previous verified site and **complete** signed catalog together. Keep
immutable old releases and the demo pin. Check the restored public URLs,
checksums and guest installs from both networks. Never replace a package in
place, restore an unverified source snapshot, or import an older trust key.
A catalog rollback doesn't revert clients. Notify affected users, provide
backup/reinstall guidance and issue a newer corrective release where needed.
For individual installations see [the recovery boundaries](installation.md#updates-and-recovery).
