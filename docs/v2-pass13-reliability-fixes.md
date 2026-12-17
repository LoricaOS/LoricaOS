# Pass 13 reliability fixes — local candidate

Follow-up to the [investigation](v2-pass13-reliability.md). This is local
qualification of a specific kernel and test payload, **not** a change to
the published Aegis 1.6.0 pin, a repair of existing disks or a release.

## Build and identity

* Aegis: `build/pass13-reliability/` (paths below prefixed `A/`).
  The starting checkout was 1.6.1 plus existing local changes. `control/`
  captured it before these edits, **including** the prior ext2 fix. The
  published-kernel comparison is therefore separate from this control.
  `candidate/` and an independent `clean/` build produced byte-identical
  `build/aegis-stripped.elf` files. The first reused the existing full
  config outputs; the second regenerated them with the CI kconfiglib
  recipe (`kconf` was not installed). Both used the local x86_64-elf
  toolchain. `A/sources.log` records the comparison.
* LoricaOS: `build/v2/reliability/` (`R/`). This is a controlled media
  rebuild, not a clean distribution build. Isolated copies of the second
  Pass 13 desktop, capability and soak roots kept the installed apps,
  loader, firmware, recovery payload and policies. The test binary was
  cross-compiled against musl. Local assembly used `LOCAL_KERNEL` plus
  `LOCAL_KERNEL_SHA256`, updated the kernel identity and update payload,
  rebuilt the factory snapshot and both FAT kernel slots, regenerated
  boot hashes and enrolled both EFI loaders. No signature or release
  checks were bypassed to represent the candidate as published.
* `R/checks/media.log` covers extraction from the actual ISOs, kernel and
  module comparisons, installed slots, recovery hash, and fixture separation.
  `R/checks/confirm.log` compares **both slots on the rebooted disk** to
  the built ELF with the expected 3 MiB slot padding. `R/before.sha256`
  records 188 prior inputs including both generations' ISOs and logs.
  Rechecking those inputs after testing gave 188 matches.

| Local artifact | SHA-256 |
|---|---|
| `A/candidate/build/aegis-stripped.elf` | `1ce4eb7e2ae8e96f9c606218838558055dfe2d2dfa138ebc4a79ed2d29020ca8` |
| `R/system/desktop.iso` | `a41b55b7caf5386d9fbdf13617b679ba2e669bc4c9682180a8006b700e6000ab` |
| `R/system/selftest.iso` | `edbd1b6419e226a32aea564511cfe9fdac7d7ab282068203d71d1dbc8c9024e4` |
| `R/soak/soak.iso` | `3ab421523fbbc4bb2868a85107f1bdaa126204ae33ce6a149192e226120828e3` |

## Filesystem

The existing `ext2_reclaim_unlinked` edit was reviewed and included
unchanged. It uses the clock, then a plausible filesystem write time,
then a nonzero value outside the inode number range. The host fixture
now also checks the displaced destination after last close and verifies
that the surviving name still identifies the source.

On fresh 192 MiB VirtIO installs, `--desktop --lifecycle --settings
--documents` passed both before and after adding the explicit replacement
and unlink checkpoints. The new driver waits for guest sync and pauses
the VM while checking a **separate** GPT partition copy. Forced read-only
`e2fsck -fn` and byte checks passed at replacement, deletion and cold
boot. The changed login worked, the settings persisted, the notes and
both revisions matched exactly, and deleted names were absent. The same
driver against an unchanged second Pass 13 ISO copy stopped at replacement
with exit 4: 317, 319 and the new replacement's 325.

A separate fresh installation confirmed `initial\n` → `updated\n`, removal
of `spare\n`, and exact results after orderly ACPI shutdown and a second
disk-only sign-in and shutdown. The orphan head stayed zero. Retired
inodes 297 and 298 had real timestamps, not `1`; forced checks passed
with both mounted-state and clean-state snapshots. Logs:
`R/checks/{install1,install2,old-control,fresh-halt,confirm}.log`.

For a fresh disposable run with matching EDK2 code and variables:

```sh
python3 tools/test-installer.py build/v2/reliability/system/desktop.iso \
  --desktop --lifecycle --settings --documents --code "$CODE" --vars "$VARS"
```

The fixture makes its own disks; it does not accept an existing target.
The ordinary lifecycle ends each session by stopping QEMU. The separate
`R/fresh-halt.py` probe exercised actual guest shutdown as well.

## Guarded stacks and shared mappings

The lost address space came from releasing the four mapped stack pages
but abandoning the unmapped fifth page. Aegis now reserves the guard
without allocating a frame for it. A shared teardown path releases only
mapped frames, performs the shootdown, and returns the **whole** reservation
as one extent. This covers init, scheduler tasks, fork, clone, spawn
(previously unguarded), unwind, wait, thread-group and deferred cleanup.
The 128-entry limit and overflow warning remain unchanged.

`R/matched/results.json` records 13 samples per kernel from isolated
instrumented builds. The probe ran identical sequential fork/exit/wait
work with checks on every child. High-water is measured in 4 KiB pages
above the KVA base, not physical memory or RSS.

| At 12,000 reaps | Starting local control | Candidate with counters |
|---|---:|---:|
| High-water at 100 → 12,000 | 19,482 → 69,418 | 19,482 → 19,482 |
| Occupied free-list slots | 128 | 7 |
| Dropped ranges (of which stack returns) | 9,854 (9,843) | 0 (0) |
| Pages lost to rejected inserts | 39,516 | 0 |
| Largest reusable extent, pages | 36 | 2,045 |

Counts are at the specified sample, not after probe shutdown. The
uninstrumented 12,000-cycle control logged 9,868 warnings; the actual
candidate logged zero. The host KVA fixture also checks every allocation
and map failure position, guard holes, coalescing and 12,000 reuse rounds.
The trace-only code lives in `A/instrument.py` and `A/trace-{control,final}/`,
not in the candidate kernel.

To compare the traces, use `R/probe-{control,final}/test/serial.log`
and the corresponding uninstrumented `R/{baseline,reuse}/test/serial.log`.
The same `R/probe.c` executable runs on the same soak root in all four
cases. Each probe verifies the wait result and status before issuing the
next fork. The trace snapshots the allocator under its lock; printing and
physical free-page sampling happen outside it. The control's stack-drop
counter labels wait-path stack returns, not every four-page object.

Anonymous shared pages now have reference-counted backing at map time,
including untouched pages. Private anonymous memory stays lazy. A saved
`PROT_NONE` leaf owns its frame without installing an accessible mapping;
the ordinary public mapping helper retains its present-page contract.
The probe's touched/untouched shared pair went from `17,0` to `111,222`
after the child wrote it. The private pair stayed `19,0`. This trades
up-front allocation for correct anonymous sharing. The private-only
`mremap` path does not resize shared mappings.

## Graphical soak

**Passed the full 600 seconds.** All 60 intervals showed fresh work
from every role, both panels started, 22 clock samples produced 11
distinct values, all five workers were reaped successfully and the guest
printed `DONE`. There were **zero** allocator warnings, worker errors,
Vigil errors or panics. The final wait totals include operations still
in flight at the last heartbeat.

| Worker | Verified completions at reap |
|---|---:|
| App windows | 401 (101 Calculator, 100 each Terminal, Editor and Sysmon) |
| Shared memfd rounds | 8,720 (34,880 child writes) |
| Full file cycles | 203,291 |
| Fork/exit/wait cycles | 36,303 |
| Pipe round trips | 24,333 |

Evidence: `R/checks/soak1.log` and `R/soak/run1/{serial.log,painted.log,clocks.log,summary.json}`.
Serial SHA-256: `e1d60445024bc6c39354b1d04b42ef7859d061ca2e9c28d7e7082aa5c85fded1`.
The additional clock coverage and per-interval app count/reap checks
were added while the VM ran. The final checker passed on a replay of
the complete captured evidence; the guest payload was unchanged.

The five roles exec the test binary for normal baseline I/O authority.
No signal, process-inspection or other policy grants were added. A
parent-created memfd carries readiness, completed work and errors. Each
worker must make progress in every interval and exit cleanly. The app
worker waits for real UI closes driven by the host. The other workers
verify four child writes per memfd iteration, write/read/compare all
64 KiB and unlink, check child exit status, and verify a transformed byte
over two distinct pipes with an exec'd responder. Waits have deadlines;
a timeout fails the disposable run rather than assuming signal rights.

The host checks both panels, the clock, 60 progress reports, the ordered
connect/visible frame/close/exit/reap sequence, five final worker reaps,
`DONE` and absence of allocator or guest errors. Run with a fresh output
directory, not as an unattended standalone guest:

```sh
python3 tools/test-soak-checks.py
python3 tools/test-soak.py build/v2/reliability/soak/soak.iso build/v2/reliability/soak/repeat
```

Failure controls used separate temporary source variants in `R/fail-*`.
A wrong reply byte, missing Calculator, worker exit 42 and a stalled
worker each caused failure without `DONE`. The stall produced a progress
failure and join timeout; the VM observation ended in 35.2 s including
boot. A separate 600 s configuration with a bad reply was rejected by the
real host driver. See `R/checks/{injections,fault-host}.log`. The
short injection runs intentionally did not drive the GUI and may also
report an app timeout; those are not normal-workload passes.

The original B soak's 47,707 warnings and one connection are historical
full-run results. An additional copy of B was rejected early by the new
driver on allocator warnings (`R/checks/old-soak-control.log`); this was
not a new ten-minute measurement. The candidate uses the same QEMU
11.0.2 `pc`/TCG, four vCPUs, 2048 MiB, VirtIO RNG and 1280×800 desktop.
Other regression VMs overlapped; no timing comparison is intended.

The app worker starts in `/home/live` with `HOME` set, rather than in
Vigil's `/`. Early probes showed that typing `exit` or Ctrl-D into a
new Terminal was unreliable here. The driver uses the visible title-bar
close control for Terminal and Esc for the other clients. Each cycle
must change the rendered central region and match both an app exit and
a successful guest wait. A hung child is reported as a failure; the host
can terminate the isolated VM, not grant the worker broader rights.

## Other checks and limitations

* Aegis x86-64 `gmake test` (including both no-init boots), x86-64
  `nocow` capability boot, and ARM64 `Makefile.arm64 test` with local
  EDK2: 44 kernel guest checks per capability boot, including the new
  anonymous sharing and protection cases. Host coverage included KVA,
  MM/COW, VMA shootdowns, process lifecycle, process/capability authority,
  ceilings, scheduler policy, fd lifetime/install/snapshot, ext2 and
  boot-harness rejection cases. The filesystem fixture used `--no-sanitize`;
  capability authority used UBSan, not ASan.
* LoricaOS selftest 18/18, live windows and documents, auth host tests,
  installer media, desktop packages, release fixtures, local kernel
  selection, boot integrity, Vigil launch/diagnostics, ext2 grow/repair.
* The ordinary QEMU helper can try to send `quit` after ACPI already
  stopped QEMU. Only the separate shutdown probe accepted that broken
  pipe, and only after observing `System halted`. The helper was not
  changed. The existing kernel linker RWX-segment warning remains.
* No physical hardware, microVM, encrypted-install lifecycle, production
  catalog, hosted CI or publication was qualified here. Old disks were
  not repaired. Published builds still use the published kernel pin.
