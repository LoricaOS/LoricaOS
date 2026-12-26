# LoricaOS 2.0.0 Alpha 1 · Stride

`v2.0.0-alpha.1` identifies **source code**, not an installation image.
Read the [desktop walkthrough](v2-stride.md) and [measurements](v2-stride-performance.md)
for the earlier local x86-64 preview. Its ISO was built before the source
tags and kernel version change. It is not an artifact of these commits.

**Kernel boundary:** this snapshot uses the Aegis development line based
on `92393b6`. It does not include the later audit fixes in
[`871e996`](https://github.com/LoricaOS/Aegis/commit/871e996) and
[`f15ab03`](https://github.com/LoricaOS/Aegis/commit/f15ab03). Those
changes need integration and retesting before distribution. Use isolated
VMs and disposable data only, not real disks, accounts or networks.

## Get all 25 source trees

Use Git, curl and Python 3.12+ on a case-sensitive filesystem. The
[source list](../tools/alpha-sources.list) pins the other 24 commits
relative to this LoricaOS tag: Aegis, Glyph, the 18 default desktop
components and four optional apps. Public branch heads are not substitutes.

```sh
git clone --depth 1 --branch v2.0.0-alpha.1 https://github.com/LoricaOS/LoricaOS.git
cd LoricaOS
python3 -B tools/check-alpha.py ../stride-sources
export COMPONENT_ROOT="$(cd ../stride-sources && pwd)"
```

The checker requires a new destination. It verifies each tag against the
recorded commit, checks version files and the Glyph protocol used by Setup,
and checks the generated release workflows. It also replays the 16 app
handoffs from their [original archives](../tools/v2-apps.list) in a
temporary directory and compares the results with the tags. **Do not apply
the patches again.** The resulting `COMPONENT_ROOT` can be used directly
for the unsigned `image` profile of [desktop packaging](desktop-distribution.md#v2-rehearsal).
Use the tagged Glyph source, not a standalone download of a `2.0.0` SDK.

The OS still consumes a kernel artifact. For local x86-64 testing, build
the matching Aegis source separately and supply the [verified local
kernel pair](../README.md#verified-local-kernel-x86-64-only). There is
no published alpha kernel hash or compatible stable desktop lock. The
standard distribution targets cannot assemble this preview from downloads.

## Version and publication

Across the set, `VERSION` is `2.0.0` and `PRERELEASE` is `alpha.1`.
The Git tag is `v<VERSION>-<PRERELEASE>`. Herald package versions remain
dotted numbers; the alpha must never occupy a stable `2.0.0` package slot.
No catalog, stable update, site deployment or hardware qualification is
implied. The [distribution checklist](release-review.md) remains separate.
