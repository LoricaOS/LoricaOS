# LoricaOS v2 Pass 13: installed ext2 and graphical soak investigation

**Disposition: keep both qualification checks open.** Neither failure is new
to the second Pass 13. They do not have a common cause.

| Symptom | Finding | Confidence |
|---|---|---|
| `e2fsck -fn` exits 4 | The first replacement save, not the second boot, leaves a free inode with deletion time `1`. The next replacement leaves another. | Confirmed by checkpoints and single-field controls on both generations. |
| Only Calculator connects; no `DONE` | The app worker cannot stop Calculator and waits for it. At the deadline the parent cannot stop that worker and waits for it. | Confirmed in isolated runs by syscall results and closing Calculator on either side of the deadline. |
| All worker error counts stay zero | The parent's anonymous mapping does not reflect the forked workers' writes. Several operations also go unchecked. | Confirmed with parallel counters and a child/parent visibility test. |
| `[VA] WARN: freelist full` | Repeated process creation loses reusable **kernel virtual address space**. The guarded stack lifetime is the leading source of fragmentation. | Overflow and subsequent allocation failures observed; exact allocation sites inferred from source and range patterns. |

This is an investigation, not a fix or a waiver. No kernel substitution,
capability-policy changes, installed-disk repair, or production code changes.

## Evidence and controls

**A** = `build/v2/performance/result/`; **B** = `build/v2/performance2/final/`.
The desktop filename is `loricaos-desktop-2.0.0.iso`; the stress fixture is
`soak.iso`, not the distribution ISO. SHA-256:

| Image | Digest |
|---|---|
| A desktop | `825fe1523d0731cbaf798e5bbc6d58ccb9bbd37560c2d3af35a347cb60b1d057` |
| B desktop | `18f736edb6de4f6070771798e192aa6a79b7339b627489f4b3b7e1c15a33cf2b` |
| A soak | `bab880555eefdf75bf64b6ac1dc8d7745248d1af11a1356a5cbcf205f9380402` |
| B soak | `d7c19c820fcb0514a4a8db3e1ebda42d3784f63a9203540c43114167929014c3` |

I compared the working copies with the originals and checked the embedded
Limine kernel and module hashes. All four kernels match the published Aegis
1.6.0 pin `d9b8e2407d503bd1f66b1b6820abe735cbda364b4bf4101359c70712d50fa97a`.
Both soak executables hash to
`5e1fa5e949cb41bde54b9567d6e8bf2fe9944686119e29667ca6fe25592353db`.
Kernel references below refer to **`v1.6.0` (`5e0d385b8b6a`)**, read via
`git show`, not to the current, already modified Aegis checkout.

Original evidence under `build/v2/performance2/`: `controls/baseline/desktop.log`,
`final/checks/desktop.log`, `controls/extra/{root.ext2,offline.log}`,
`controls/old-soak/serial.log`, `final-soak/serial.log`,
`profile/final-soak.log` and `final/checks/soak-report.json`. The original
B serial SHA-256 is `28f9f2584ee04980fc8fd4de011c8ecd1594f8ef2f328b351ec29538348f0a21`.
Fresh disks, snapshots, logs, copied drivers and instrumented images lived
only in temporary storage. The observations below are the retained record
of those runs. Host: Apple M3 Pro, QEMU 11.0.2 x86-64 TCG. A/B guests ran
concurrently with the same options within each comparison. Other probes
overlapped; these are functional controls, **not** throughput comparisons.

## 1. Installed filesystem

### Where it starts

I used the setup, sign-in and session functions from
[`test-installer.py`](../tools/test-installer.py) and the real
[`document_guest.py`](../tools/document_guest.py) workflow. Both installations
passed cancellation and non-target disk checks, then passed the initial
offline check. The usual driver checks the disk after installation and
after the second session, **not in between**. In the copied driver I also
extracted the GPT root partition after the first session and recorded the
nonzero check status separately from the byte checks.

I replayed individual actions from fresh post-install copies. At each
checkpoint I verified completion of guest `sync` with the conditional
`sleep` witness, paused QEMU, extracted a separate root image, and ran
`e2fsck -fn` 1.47.4 and read-only metadata/content checks on that image.
No checker operated on the attached disk. Both generations gave this sequence:

| Checkpoint | Live directory entries | Forced check: exit / flagged inodes |
|---|---|---|
| Installed, first sign-in, then Settings → Light | No journal documents | 0 at each |
| Files creates empty `journal/notes.txt` | `notes.txt` 317 | 0 |
| Editor saves `morning\ncoffee\n` | `notes.txt` 318 | 4 / 317 |
| Files copies to `draft.txt`, then renames to unused `review.txt` | 318 and 319; rename retains 319 | 4 / 317 at both |
| Editor saves `revised\n` over `review.txt` | 318 and 320 | 4 / 317, 319 |
| Orderly guest `shutdown` after those saves | 318 and 320 | 4 / 317, 319 |
| Full workflow, end of first session, then second disk-only sign-in and reopen | Same documents plus archive and `untitled.txt` | 4 / 317, 319 at both |

The normal QEMU quit leaves `s_state=0` and the next boot reports an
unclean unmount. That warning is expected for this harness. It **does not
explain the two inodes**: after guest shutdown both guests logged sync,
ACPI S5 and `System halted`, and `s_state=1` still yielded exit 4. On the
smaller shell reproduction below, `e2fsck -n` without `-f` simply reported
the clean volume and returned 0. Do not remove `-f`.

### Cause and persistence

The staged Editor's `save()` calls `glyph_file_write`. In Glyph's
`lib/glyph/document.c:commit`, replacement writes and syncs a sibling
temporary file, then renames it over the old entry. Aegis
`kernel/fs/ext2.c:2865–2870` releases the displaced destination;
`ext2_reclaim_unlinked` (2033–2057) frees its blocks and inode bitmap bit,
clears size/block count and writes **`i_dtime = 1`**. Ordinary unlink also
calls that function. Renaming to an unused name did not retire an inode.

In the saved B capture and fresh A/B results, 317 and 319 were **not
allocated**, had zero links, size and blocks, and each contained
`01 00 00 00` at its deletion-time field. The superblock orphan head was
zero. Live files 318 and 320 were allocated, one link each, 15 and 8 bytes.
No further checker errors appeared. This is an invalid deletion marker
interpreted as an orphan link, not evidence of two missing live files.

I varied only the indicated fields on independent, disposable copies of
each failing snapshot. These were diagnostic controls, never booted or
counted as successful lifecycles. On this layout the two little-endian
32-bit fields were at root-relative byte offsets 105492 and 106004.

| Change on a copy | `e2fsck -fn` result |
|---|---|
| None, or set only the clean bit | 4, both flagged |
| Substitute 317's recorded mtime for its dtime | 4, only 319 flagged |
| Substitute 319's recorded mtime for its dtime | 4, only 317 flagged |
| Substitute both mtimes, leave the dirty state untouched | 0 |
| Zero both dtime fields | 4, different error: deleted inode has zero dtime |

This isolates the [Pass 03 deletion-time issue](v2-passes.md#03--desktop-distribution).
The local Aegis checkout already contains an uncommitted change and tests
for it. The tag used here still writes `1`, as does the `v1.6.1` source
tag. A local change or a version label is not proof of a fixed release.

**Impact:** `untitled.txt` contained `riverdocument`, notes and both copies
of the revision matched the exact bytes above, `draft.txt` was absent,
and `light=on` and `glass=1` persisted. The changed password worked. Even
the entire 191,872,512-byte partition had the same SHA-256 after sessions
one and two within each run (A `60b7855536226845…`, B `7c18a00220c4ee8c…`).
No content loss was observed in this workflow. That does not establish
crash safety or make uncorrected filesystem errors acceptable.

### Reproduction and proposed review

On each **disposable** install, in a fresh guest directory, run:

```sh
echo first > original && echo next > copy && sync
mv copy original && sync
rm original && sync
shutdown
```

Extract the root by GPT boundaries and check separate snapshots between
steps as above. Creation passed; replacement retained `next\n` but flagged
297; unlink added 298. This needs neither Settings nor Editor. Inode
numbers depend on allocation history. For the original workflow use
`python3 tools/test-installer.py "$desktop_copy" --desktop --lifecycle --settings --documents --code "$code" --vars "$vars"`
with matched x86-64 EDK2 firmware, Q35, two CPUs, 1536 MiB and a fresh
192 MiB VirtIO disk. The unmodified driver reproduced the final failure
on A and B (Python exit 1, `e2fsck` exit 4). One additional B attempt
timed out waiting for the installer cancellation marker before any
installed session; the unchanged retry reached both boots. That early
timeout is not filesystem evidence.

**Proposed:** review the existing Aegis reclaim change for a valid deletion
timestamp and a safe nonzero fallback outside the inode range before clock
initialization. Check unlink, replacement, last-close deferral, early clock,
inode reuse and filesystem growth. Qualify a newly pinned artifact on **fresh**
disks at each checkpoint including orderly and abrupt exits. Require both
zero forced-check status and exact contents. Keep the atomic save path.
Treat previously affected volumes as a separate offline maintenance decision;
fixing future reclaims would not rewrite old records.

## 2. Graphical stress: distinguish a live desktop from working tests

### Matched stock runs

I ran **unmodified copies** of both soak ISOs, no installed disk, no input,
with the [`test-soak.py`](../tools/test-soak.py) machine options: `pc`,
`-cpu max -accel tcg -smp 4 -m 2048M`, standard VGA, `-nodefaults`,
VirtIO RNG, serial file and a monitor. A scratch observer started its
clock at `[STRESS] start`, recorded readiness independently, sampled the
same top-bar rectangle every 28 seconds and allowed 96 seconds after the
last heartbeat. This avoids losing the A run at the driver's mandatory
dock check. It does **not** waive that failure.

| Evidence | A replay | B replay | Saved B run |
|---|---:|---:|---:|
| Heartbeats through 600 s | 60 | 60 | 60 |
| Shell / dock ready | yes / no | yes / yes | yes / yes |
| Churn app connections | 1 Calculator | 1 Calculator | 1 Calculator |
| `freelist full` before the 100 s heartbeat | 47,342 | 48,271 | 47,703 |
| `freelist full` in final serial log | 47,346 | 48,276 | 47,707 |
| Clock samples / distinct hashes | 25 / 12 | 25 / 12 | 25 / 12 |
| `DONE` after grace period | absent | absent | absent |

The replays reached `t=600s` at 603.0 / 602.8 s host elapsed. Both
clock crops changed again around 649 s. Both monitors still returned
`VM status: running` before host quit; neither final log contained even
an untagged `DONE`. The new serial SHA-256 prefixes were
`9cd9eb2740159307` / `4aa5a0eaf7318fac`.

A had six Vigil dock exits (127), consistent with the previously diagnosed
short service read. B had both panels. Both had Lumen, the shell and a
moving clock. The Lumen probe and panel connections are **not** repeated
app launches. No panic was seen. The original B driver timed out with
`no heartbeat` after 90 s of silence; its last heartbeat was already
`t=600s` at 602.3 s host elapsed. The parent does not promise heartbeats
during cleanup. After 600 s the missing event is **completion**, not
heartbeat 61. The host timeout ends observation; it is not a guest
power-off request.

### Why Calculator stays up and the parent never finishes

The four candidates present in both roots, in selection order, were
Calculator, Terminal, Editor and Sysmon. In
[`stresstest/main.c`](../user/bin/stresstest/main.c) the parent forks
five workers. Worker 0 forks and execs its first client, sleeps two
seconds, issues `kill(pid, SIGKILL)` and **unconditionally** calls
`waitpid(pid, NULL, 0)` (lines 74–83). At the deadline the parent does the
same to its workers in index order (241). `DONE` is below that loop.

On the pinned kernel `sys_process.c:init_child_authority` clears usable
capabilities for a new non-thread process. Workers enter their functions
directly after fork. Exec gives the GUI client its own policy; it does not
grant the supervising worker permission to signal it. Even the original
exec'd `/bin/stresstest` has no dedicated policy in either root.
`kernel/cap/cap_policy.c:633` excludes `PROC_READ` from baseline;
`kernel/syscall/sys_signal.c:338–349` requires it with write rights to
signal. UID 0 is not a substitute. These denials are expected.

**Causal controls.** Only in temporary images I replaced `/bin/stresstest`
with a diagnostic build from the same source, retaining service identity,
kernel, apps and policies. I recorded per-worker stages, PIDs, return
codes, errno and completed iterations in a parent-created shared memfd;
the parent emitted serial records. The first 30 s A/B probes preserved
the blocking waits. Both showed four candidates, one launch, failed
signal (`-1`, `EPERM`), entry to the client wait, no return, then the
parent's failed signal (`EPERM`) and entry to the worker-0 wait. The last
`/proc/stackshot` open returned `EPERM` and the parent **passed** that
code. It was not hanging inside a stack dump.

| Discriminating test | Result |
|---|---|
| Unmodified A and B, separate boots, Esc after the 10 s heartbeat | `[CALC] exit` then `[TERM] connected` in both, even with VA warnings. |
| App worker alone, 10 s, close Calculator while time remains | Both advanced to Terminal and waited again. Zero VA warnings. |
| Same probe, wait for parent's failed signal, then Esc | Both emitted Calculator exit, successful worker reap and `DONE` within the 2.1 s observation window. Zero VA warnings. |
| Nonblocking parent wait on separate 20 s probes | Worker 0 was still outstanding (`waitpid` returned 0); the other four were reapable in the A all-worker probe. This modified wait is diagnostic only. |
| All except app worker, blocking joins, 180 s | All four workers reaped, `DONE` on A/B despite 37,358 / 38,818 warnings. |
| All five, B, 180 s | Worker 0 was at the same wait in all 36 samples. Closing Calculator after the deadline released all five joins and produced `DONE` despite 47,555 warnings by the end of observation. |

The two waits explain both missing churn and missing completion without
requiring a compositor hang, scheduler-wide stall, or host parser failure.
The 600 s runs were not instrumented; the wait locations there are inferred
from these controls, not from a kernel stack trace. A host timeout extension
alone would not make a client exit.

### Why zero errors do not establish health

* **Reporting channel.** `g_err` is `MAP_SHARED | MAP_ANONYMOUS` (203).
  On both images a fork child wrote `321` into that mapping and a
  `MAP_SHARED` memfd mapping. After successful wait, the parent saw
  **0 versus 321**. In a five-worker run it saw all five memfd sentinel
  writes and none of the anonymous ones. The pinned `sys_memory.c:375–379,
  544–595, 641–647` routes anonymous maps through `VMA_MMAP`, not the
  shared memfd path. Atomic increments cannot make separate pages shared.
* **Workers lack their assumed I/O rights.** On both generations a direct
  fork child got `EPERM` on `memfd_create`, file creation, stderr write,
  and pipe read/write, although `pipe()` succeeded. The exec'd parent
  succeeded at memfd creation, creating a test file and a pipe byte
  round trip. See `sys_memory.c:1237`, `sys_file.c:60,970` and
  `sys_io.c:102,381`. The missing worker-side startup print is not proof
  that no apps were found.
* **Measured consequence.** In the 30 s diagnostic A/B runs the mirrored
  memfd worker error totals were 13,365,716 / 15,840,203 and filesystem
  errors 4,878,123 / 5,731,097; neither completed a single iteration.
  The loops immediately retry. The parent still printed zeros. The pipe
  worker forked and waited, but ignored failed byte transfers. Even with
  working I/O, one pipe with both ends held on both sides permits reading
  one's own request; there was no byte assertion. The filesystem loop
  only checks one read length, not the full written payload. No actual
  memfd coherence success or filesystem stress coverage can be claimed.

### VA warnings: independent and consequential

`kernel/lib/va_freelist.c:77–82` logs and drops an unmergeable range
when its fixed array is full. The **128** entries and high page numbers
identify the global kernel allocator (`kernel/mm/kva.c:36–86`), not
the process mmap list (64, bytes). In the ordinary KVA free path the
physical frames have already been released before the range is offered
for reuse (`kva.c:295–313`). This is not a measurement of RAM loss.

The saved B log contained **47,707 complete, distinct, non-overlapping**
range records. Lengths 1, 2, 4 and 32 pages occurred 346, 21,361, 14,839
and 11,161 times respectively: **459,576 pages = 1,795.22 MiB** of
discarded VA. The highest exclusive end was just 14 pages below the
top of the 64-bit address space. Almost all warnings arrived by 90 s;
the subsequent near-plateau is not evidence of recovery.

* A matched 10 s fork-only workload emitted 2,806 / 5,891 warnings;
  pipe-only emitted 2,690 / 3,562. Both use repeated fork/exit/wait.
  Neither needs an app connection. A B memfd + filesystem-only probe
  produced none, but was looping on denied operations.
* A bounded control used **one child at a time**, checking PID and exit
  status on every reap, with no app or pipe work. A/B completed 600/600
  with zero warnings. At 2,400 cycles there were 0 / 327. At 6,000
  successful cycles there were **2,591 / 3,888**. Of these, 2,586 / 3,885
  were four-page ranges; 2,582 / 3,881 consecutive pairs were four-page
  ranges with bases exactly **five pages apart**. Onset depends on layout
  and timing; there is no fixed fork threshold.
* In the 180 s B all-worker probe the fork and pipe workers stopped
  completing iterations at 22,070 and 19,248 respectively. By the 141 s
  sample both reported errno 12 (`ENOMEM`), with 47,528 warnings.
  Completions stayed flat to the final sample while the error mirrors rose
  to 42 and 17,346. The parent still reported zero. The app had been
  waiting since the first sample, long before this degradation.

**Likely mechanism.** `sys_process.c:787,889–902,1023` reserves five pages
for a forked kernel stack, unmaps the guard and frees its frame, then
records only the four usable pages above it. Reap returns only those
four (`1284–1285,1355`); the source explicitly notes abandonment of
the guard VA. That strands a gap and prevents adjacent free extents from
merging. The measured five-page spacing is a close match. Once the
128 slots are full, larger frees can also be lost: `vma.c:670–704`
uses 32-page tables, and process records use two pages. Four-page records
are not uniquely stacks. The KVA bump fallback has a finite upper bound.
The observed ranges and `ENOMEM` strongly suggest virtual-space pressure;
they do not individually identify every caller, prove physical exhaustion
or rule out other sources of fragmentation. No kernel instrumentation
was used.

### Minimal soak reproductions

1. For normal qualification run
   `python3 tools/test-soak.py "$soak_copy" "$new_output_dir"` per image.
   Use a new directory each time. Expect A to fail early waiting for the
   dock. For a matched long capture, use the same QEMU command and
   `qemu_guest.machine` in a copied observer, record missing markers rather
   than aborting at `[DOCK] ready`, start at `[STRESS] start`, and keep the
   VM alive through the completion grace period. Apply `check()` to the
   complete serial bytes and clock hashes. Record monitor status **before**
   host quit. Count literal markers, not only line starts: serial writes
   interleave. Never count a diagnostic bypass as a qualification pass.
2. On a separate stock boot, after Calculator and heartbeat 10, send
   Esc once and observe Calculator exit and Terminal connect. For the
   cleanup control rebuild only the test executable in a scratch image,
   limit it to app churn for 10 s, log both signal results and the
   before/after waits, then send Esc only after the parent's failed
   signal. Keep the original waits, policy and service path.
3. To check the counters, pre-map one shared anonymous page and one shared
   memfd page in the parent. Have one non-exec fork child write distinct
   sentinel slots, exit, and read both back in the parent after wait. For
   worker traces mirror existing `bump()` calls in separate memfd slots;
   sample attempts, successful work, errno and the last stage independently.
4. To isolate VA behavior, select only fork-storm in a temporary test
   image. Bound it to 6,000 sequential fork → immediate normal child exit
   → verified wait cycles, pausing 100 ms every 100. Compare to 600 cycles,
   resetting the VM between trials. Parse each `base` and `len` as hex
   pages. Repeat with the original workers minus app churn to separate VA
   loss from missing completion. Regenerate boot hashes for each test
   root; never change the kernel or disable verification.

### Proposed fixes and regression gates

1. **LoricaOS guest test:** use explicitly exec'd role-specific workers
   with only the rights each role needs. Use cooperative app close or
   host-driven UI churn with observed connect, paint and exit. Do not
   make capabilities ambient, grant broad signaling to ordinary apps, or
   assume a parent grant reaches a fork-only child. Bound every join with
   a monotonic deadline, check launch, signal and wait status, and report
   the outstanding role/PID on timeout. Never emit success with a live
   child. Test missing executables, denied actions and a non-exiting app.
2. **Truthful progress:** use an explicitly shared, tested channel with
   per-worker counts and a startup handshake. Require successful iterations
   in each time window; fail fast or back off on persistent denial. Check
   byte counts and data for both directions using distinct pipes, verify
   the full file payload and unlink, and require actual memfd child writes.
   Inject a known child error and require a nonzero final result. Review
   anonymous shared-map semantics separately in Aegis: implement real
   sharing or reject unsupported semantics explicitly. Test touched and
   untouched pages across fork, with private and shared memfd controls.
3. **Aegis KVA:** review stack reservation and teardown together. Preserve
   the unmapped guard while live; recycle the whole reservation only once
   the stack is unused, without freeing the guard frame twice. Audit clone,
   fork, failure unwind and other stack owners. Account for overflows
   independently of logging; size or redesign free-range tracking from
   measured fragmentation rather than merely silencing warnings. Record
   reserved, mapped, reusable and dropped pages by owner, largest extent,
   bump high-water and free physical pages. Require stable reuse after
   warm-up, no dropped ranges, no `ENOMEM` and continued successful work
   across repeated bounded batches and the mixed soak.
4. **Host driver:** distinguish readiness, progress timeout and final
   join timeout. Preserve logs on every failure. Require both panels,
   an advancing clock, sustained app cycles, actual worker progress, clean reaps,
   `DONE` and no allocator warnings. A zero exit, a live clock, or a final
   zero tally alone is insufficient. Re-run the intact 600 s gate on both
   a control and a candidate after review.
