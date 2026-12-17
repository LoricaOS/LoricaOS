# Afterglow: diskless desktop under load

[The check](../tools/test-desktop-pressure.py) asks whether a real live
session can still switch windows, save a file and display new shell output
with six clients open, then do useful work after five of them close. It is
a short functional control for [resource pressure](v2-work-plan.md#147-resource-pressure),
not an input-to-frame benchmark or a minimum-RAM recommendation.

## Reproduce

Use the unmodified x86-64 [Stride](v2-stride.md) live ISO with normal
`live` autologin, dark appearance and the standard 1280×800 display. From the
LoricaOS checkout, with Python 3.11+ and `qemu-system-x86_64` on `PATH`:

```sh
umask 077
nice -n 15 python3 tools/test-desktop-pressure.py "$ISO" --captures pressure
```

`$ISO` is the path to the ISO, not its containing directory. Keep
`qemu_guest.py` and `test-desktop.py` beside the test; no extra Python packages,
kernel changes, guest probes, credentials or special boot flags are needed.
The default runs **2048, 1536, 1024, 768, 512, 384 and 256 MiB** in that order,
one fresh VM at a time. To run a subset, append e.g. `--memory 512 256`.
The last tier is exploratory, but a failure there still exits nonzero.

Each VM uses Q35, TCG, `-cpu max`, two vCPUs, standard VGA, VirtIO entropy,
the ISO as CD-ROM, no writable drive and no NIC. QEMU's monitor and serial
output are local. Guest writes stay in the disposable live session. Omit
`--captures` for temporary output; otherwise use a fresh directory. Each
`<size>MiB/` holds `serial.log`, PPM screendumps and, **only on success**,
`result.json` with the ISO SHA-256 and guest memory samples. Existing tier
directories are not reused. The first failure stops the run.

## What counts as a response

1. Wait for autologin and the dock. Use PS/2 input and `Alt+Space` to open
   Terminal, tile it left and sample **base**. This includes Terminal and
   the shell, not just the bare desktop.
2. Tile Files on the right and require the two window close controls on
   screen. In Files, use `Ctrl+E` to create `/home/live/work.txt`. Save
   `314159` followed by a newline in Editor. Start Calculator, Settings
   and System Monitor. Find exactly one `calculator` match in Monitor.
3. Activate the existing Terminal through Windows search (`Alt+Space`,
   `Ctrl+W`). Sample **loaded** and require the saved line on screen.
   Switch back to Editor, append `271828` and a newline and save again.
4. Return to Monitor, Settings, Calculator, Editor and Files in turn.
   Press Escape and require each client's exit marker and its parent's
   reap marker. In the original Terminal, sample **warm** and require
   both saved lines in order.

At each sample the driver clears the Terminal with `Ctrl+L`, types
`echo 0123456789` and then `cat /proc/meminfo` (adding `work.txt` after
creation). The graphical PTY is not echoed on serial. The check reads
the **rendered** digits in the same frame as the calibration line, in
the left tile's 8×16 cells. Look at `base.ppm`, `loaded.ppm` and `warm.ppm`
to review the numbers. A login banner, a serial launch record, a moving
clock or the command echo alone cannot pass. A change to the Terminal
layout or meminfo format can also fail this check; inspect the capture
before diagnosing the guest.

The driver allows 60 seconds for autologin, 20 more for dock readiness,
10 seconds per application action, and 8 seconds for a reap or readable
sample after input. These are failure bounds, not latency measurements.
Unexpected session or client replacement, fatal diagnostics or inconsistent
memory counters also fail the run. The loaded sample must show less free
memory than both the base and warm samples.

## Accounting and limits

The Aegis `/proc/meminfo` counters are system-wide 4 KiB page counts
expressed in KiB (despite the `kB` label). **Used = MemTotal − MemFree**.
`MemTotal` describes managed memory, not the QEMU setting. `MemAvailable`
currently mirrors `MemFree`; the driver checks that agreement, alignment
and a constant total near the selected tier. The samples include `cat`
and other concurrent activity. They are not peaks, per-process RSS, sums
of virtual mappings, host QEMU RSS or a leak test.

There is no attempt to exhaust RAM, trigger an allocation failure or
qualify a sustained soak. A pass demonstrates this bounded workload on
the identified image, not a general guarantee under memory exhaustion.

## Stride results

All seven fresh boots on `fishbowl` passed the file, focus, process and
memory checks with ISO SHA-256
`86a556d2b70e7594c67744085012c685da94ff5d725cf94e3a2145c05d037bab`.
Figures are **used KiB** for the entire system, not just the apps.

| VM MiB | Base | Six clients | Warm | Warm − base |
| ---: | ---: | ---: | ---: | ---: |
| 2048 | 114172 | 160184 | 114288 | 116 |
| 1536 | 113916 | 159928 | 114032 | 116 |
| 1024 | 113652 | 159668 | 113772 | 120 |
| 768 | 113528 | 159540 | 113644 | 116 |
| 512 | 113396 | 159412 | 113516 | 120 |
| 384 | 113332 | 159348 | 113452 | 120 |
| 256 | 113268 | 159284 | 113388 | 120 |

Even the 256 MiB run had 102228 KiB free at the loaded sample. This
does **not** show how the allocator behaves close to exhaustion. For
response-time measurements, see [desktop latency](v2-stride-performance.md).

## Negative controls

In a separate host-side check, `read_terminal` rejected a blank frame,
a different RAM tier, stale base and loaded frames in place of the next
step, reversed expected lines, a damaged document digit and a mismatched
`MemAvailable` row. The tests used captured 256 MiB preview frames and
in-memory changes, not guest corruption. The CLI also rejected 128 MiB,
a repeated tier and reuse of a previous capture directory.
