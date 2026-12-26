# Stride: desktop draw time and input latency

**In this test, Stride was faster than both 1.6.2 and Afterglow for
every measured action.** Across seven equally weighted actions the median
time from input to changed guest pixels fell from 24.50 to 7.15 ms versus
1.6.2 (71% lower). The 95th percentile fell from 42.45 to 13.90 ms.
This measures a QEMU desktop, **not a physical ThinkPad**. The native
paint test below measures a different part of the path.

The requested 1.6.3 baseline could not be identified in the OS tags,
release records or version history. The old baseline is the published
[1.6.2 desktop](https://github.com/LoricaOS/LoricaOS/releases/tag/v1.6.2),
not a reconstructed 1.6.3. Afterglow is the prior local v2 ISO. All timings
use the normal appearance and motion settings. No solid theme, disabled
blur, timing build, guest instrumentation or accelerated display.

## From a key or mouse event to changed display pixels

Milliseconds, **median / p95**. Each cell pools 30 measured events on
each of two boots, using a new VM for the loaded scenario. [Samples](stride/latency.csv)
are in observation order, not sorted. The percentiles use nearest rank.

| Action | 1.6.2 | Afterglow | Stride |
| --- | ---: | ---: | ---: |
| Type in Run | 12.10 / 22.61 | 11.21 / 19.54 | 6.03 / 11.13 |
| Type in Editor | 22.57 / 37.35 | 15.69 / 23.03 | 7.37 / 12.95 |
| Drag Editor by its title | 25.42 / 41.22 | 12.05 / 16.89 | 8.25 / 14.55 |
| Type at the Quick Terminal prompt | 28.89 / 35.51 | 33.16 / 44.62 | 6.88 / 10.11 |
| Calculator over Editor | 23.26 / 29.07 | 28.11 / 36.86 | 6.82 / 13.20 |
| Run over both applications | 15.71 / 24.77 | 29.95 / 37.62 | 5.99 / 13.98 |
| Editor over System Monitor and Files, 512 MiB | 29.35 / 54.99 | 49.02 / 67.92 | 8.10 / 17.11 |

| All 420 actions per image | Median | p95 | Maximum | Over 1/60 s | Over 1/30 s |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1.6.2 | 24.50 ms | 42.45 ms | 94.19 ms | 337 | 71 |
| Afterglow | 24.74 ms | 55.96 ms | 95.59 ms | 274 | 118 |
| Stride | 7.15 ms | 13.90 ms | 26.21 ms | 7 | 0 |

The two thresholds were set in the driver before measurement. They
describe response budgets, **not** dropped frames or guaranteed refresh
rates. Stride still exceeded 16.67 ms four times in the loaded run, twice
in Calculator and once in stacked Run. None exceeded 33.33 ms.

### What the test includes

`fishbowl`, Ryzen 9 7900X, Linux, QEMU 10.2.1 TCG, Q35, `-cpu max`,
two vCPUs, standard VGA at 1280×800×32, no NIC or writable disk. Ordinary
boots use 1536 MiB. The separate 512 MiB test opens Files, a refreshing
System Monitor and Editor in that order. This is not a RAM-only
comparison: both the workload and guest size change.

[The driver](../tools/bench-desktop.py) starts a monotonic host clock
immediately before sending a PS/2 key or relative motion. It checks the
guest's standard VGA display against a QEMU screendump, then samples a
short strip in that display until the calibrated output appears. For drag
the probe is at the moving window edge, not the pointer. For typing it
is on the typed glyph, not a success message or the clock. The prompt
check permits a blinking cursor when erasing but requires the glyph
on insertion. Reverse actions restore the prior state and are not timed.
Two extra cycles per action warm the path.

Times include input delivery, scheduling, client rendering, IPC, composition,
presentation to guest display memory and observation. The poll sleeps
0.6 ms between misses; median sample-read cost per boot was 0.25–0.48 ms.
Neither cost was subtracted. This is time to the selected pixels, not a
barrier for every pixel of a frame, app startup, key repeat or physical
scanout. The versions use their own apps, fonts, glass and kernels. The
host was shared with other checks, and CPU affinity did not reserve CPUs.
For example, the 1.6.2 loaded medians were 44.66 and 24.97 ms. Don't read
small differences as hardware predictions.

### Reproduce

Use Python 3.11+ and QEMU with the same display configuration. For each
image run both commands with a distinct output prefix. Run order was
1.6.2 → Afterglow → Stride → Stride → Afterglow → 1.6.2, ordinary then
loaded in each pair. The test fails if the sampled change cannot be
verified. A different layout or VGA monitor format may need calibration.

```sh
nice -n 15 taskset -c 7,8,9 python3 -B tools/bench-desktop.py "$ISO" \
  --ram 1536 --samples 30 --output "$prefix-ordinary.json"
nice -n 15 taskset -c 7,8,9 python3 -B tools/bench-desktop.py "$ISO" \
  --ram 512 --loaded --samples 30 --output "$prefix-loaded.json"
```

| ISO | SHA-256 |
| --- | --- |
| 1.6.2 | `01536bf20e73adba890ab9aa810f4180a7e6da21aef29a923a2cf046bc9dd33e` |
| Afterglow | `43bf8ed8a87444666ae683846bfc2f9f2819894e2bb9312e7fee9a594d70db2e` |
| Stride | `86a556d2b70e7594c67744085012c685da94ff5d725cf94e3a2145c05d037bab` |

## Native paint cost

Microseconds per frame, median of three runs, each averaging 100 measured
updates after ten warm-ups. [Batch results](stride/paint.csv). Same host,
CPU 6, GCC 15.2 `-O2`, normal x86-64 SSE2, RAM-backed 1280×800 XRGB
framebuffer. The driver includes the full client-to-shared copy on a
submit, the version's server copy or damage scan and Lumen painting into
the framebuffer. The drag runs the pointer handler. A forced rebuild
starts from retained content. Client drawing, socket traffic, physical
video writes, outside services, dock, top bar and input scheduling are
not included. These numbers should not be added to the guest measurements.

| Paint case | 1.6.2 | Afterglow | Stride | Less time vs 1.6.2 |
| --- | ---: | ---: | ---: | ---: |
| 10×16 text change and distant footer, 640×460 | 1094.98 | 691.19 | 144.34 | 87% |
| Drag that window | 956.94 | 651.98 | 251.38 | 74% |
| Replace every client pixel | 1071.40 | 586.16 | 217.52 | 80% |
| Text and footer on an overlapping 400×400 window | 870.27 | 953.19 | 72.04 | 92% |
| Full desktop redraw with two overlapping windows | 4579.40 | 3327.10 | 925.27 | 80% |

From the Stride Lumen checkout, run the same
`nice -n 15 taskset -c 6 sh tools/bench-paint.sh "$LUMEN" "$GLYPH"` driver
on each matching source pair. For 1.6.2 use Lumen `v1.3.1` (`78a1ce73`)
and Glyph `v1.2.3` (`06e40636`); the two v2 pairs are local development
snapshots, not tags. The synthetic windows use the respective title fonts,
generic title artwork, an identical generated background and the
respective frost formats. Opening animations are off for this steady
state test. Per-frame assertions check changed ink and drag geometry.

## Where the time went

- Glyph compares optimized drawing with its previous pixel output, including
  row padding. A separate `make bench-draw` run reduced radius-10 blur of
  1366×768 from 10.10 to 1.78 ms. The x86-64 path uses SSE2; there is a
  scalar fallback. This is a primitive benchmark, not the desktop result.
- Lumen compares incoming content with its existing window surface. It can
  skip unchanged frames, preserve glass below moving windows, clip repairs
  through overlapping translucent layers and skip occluded presentation.
  One 256 KiB scratch area serves blur patches or changed-span comparison.
  Large or ambiguous changes fall back to the normal stack painter.
- Quick Terminal marks row-local edits rather than the full dropdown. The
  cursor normally saves its background from RAM instead of reading the
  video aperture. Animation waits can wake on input. No protocol expansion
  or new kernel privileges were required.

The [six-client memory run](v2-desktop-pressure.md) checks that the desktop
can still do work at lower RAM sizes. A physical ThinkPad run, continuous
drag pacing, long sessions, and device-specific framebuffer bandwidth
remain separate qualification work.
