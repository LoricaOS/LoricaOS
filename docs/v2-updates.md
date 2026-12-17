# 14.4 · Update and rollback decisions

[Work plan](v2-work-plan.md#144-updates-and-rollback) ·
[What runs today](installation.md#updates-and-recovery) ·
[Qualification record](v2-passes.md#144-update-fixtures)

**Local fixtures only.** Keep the installed ESP read-only. Package rollback
on a bootable system is not whole-system rollback. The designs below are
recommendations for review, not approval to change boot selection, modify
partitioning, grant offline authority or publish an update.

## A · Herald compatibility

New [transaction records](../user/bin/herald/transaction.c) consist of one
phase line followed by `schema=1`, each terminated by LF. The four exact
legacy one-line records remain readable. Reject unknown phases or schemas,
partial records, extra bytes, and a transaction directory without state.
Never interpret an unknown state as instructions to replay the journal.
Recovery still requires administrator authorization.

| Phase | On the next authorized operation |
| --- | --- |
| `prepared` | No live application yet. Discard staging. |
| `applying` | Replay the protected rollback journal before accepting another operation. |
| `pending-kernel` | Retain backups. Require explicit rollback or completion following the existing kernel comparison. |
| `committed` | Finish cleanup; never replay the old journal. |

### Interrupted package recovery

The rollback path checks journal syntax and the presence of regular
backups before restoring a prefix. Explicit rollback publishes `applying`
**before** replacing the first live file. A subsequent authorized recovery
therefore continues restoring, not finalizing. A synced scratch copy is
renamed over each destination; replay never consumes its backup. For
idempotent removal, check for actual absence with `lstat` rather than
assuming a missing name always gives `ENOENT` from Aegis `unlink`.

Herald checks the Aegis sync result. Only after the live files are synced
does it rename the complete transaction to `transaction.retired` beside
it. Flush that rename before deleting any backups. With no active
transaction, the next authorized operation may finish deleting a partially
removed retired tree. An active directory without a recognized state
still stops recovery. An error after a state rename is not proof of a
rollback: inspect the installed state before retrying.

The [interruption driver](../tools/test-update-interrupt.py) uses a
fresh server install, two dummy owned files and, for the pending cases,
a synthetic protected journal. Only a private copy of Herald has the
[stop wrapper](../tools/herald-cut-probe.c). The wrapper syncs and waits
after one selected operation, then the host stops the VM. Reboot that
disk without repairing it, enter a normal administrator-authorized
operation twice, and compare files, database, owners, pending marker,
release metadata, user document and complete ESP. This needs no signing
key and proves neither authenticated package delivery nor survival of
arbitrary device writes, damaged backup contents or lost storage barriers.

```sh
gmake update-interrupt-test LIFECYCLE_SERVER=build/v2/power/pid/server.iso \
  STATIC_CC="$PWD/build/installer-dev/static" OVMF_ARGS="--code $CODE --vars $VARS" \
  SESSION_CAPTURES="--captures $OUT"
```

### Release metadata

The signed `loricaos-release` manifest now declares `class=system`, the
native `arch`, `update-schema=1` and `update-profile=server`, `desktop`
or `both`. The shared [package builder](../tools/make-update-package.sh)
and distribution checks require `both`. This describes the **installed**
profile, not a request to change it. The protected `desktop` package
record and the executable Bastion used by Vigil's boot inference must
agree. A partial installation is not an implicit server.

[Herald](../user/bin/herald/main.c) checks signed local packages and the
entire authenticated download set before `txn_begin`. The installed
release must exist. Require a dotted numeric version (up to 31 bytes,
1–19 digits per component). Same-version repair is allowed, but an
environment override for ordinary packages cannot downgrade the system
release. The repository index must match the archive ID and version.
Only the release may carry the protected pending marker. Refusal leaves
the installed package set unchanged; fetching may populate the cache.
This doesn't prove arbitrary archive correctness, crash-safe replay of
corrupt backups or compatibility with older updater binaries. Do not
replace an existing catalog slot with a rebuilt archive.

## B/C · Boot inventory and choice

The [offline verifier](../tools/test-boot-assets.py) accepts regular
8 MiB **unsigned development ESP** files, not a raw disk. It checks FAT16
geometry and both allocation tables, counts free clusters, reconstructs
the profile-specific Limine config from independent inputs, and compares
both EFI binaries with the pinned bundle after config enrollment. The
current layout expects **two identical padded copies**, not a trial.

| Asset | Desktop bytes | Server bytes |
| --- | ---: | ---: |
| `boot/aegis.elf` | 3,145,728 | 3,145,728 |
| `boot/aegis.old` | 3,145,728 | 3,145,728 |
| `boot/recovery.img` | 1,048,576 | 1,048,576 |
| `limine.conf` | 1,758 | 1,035 |
| `EFI/BOOT/BOOTX64.EFI` | 348,160 | 348,160 |
| `EFI/BOOT/BOOTIA32.EFI` | 360,448 | 360,448 |
| **Free after allocation and filesystem overhead** | **253,952** | **254,464** |

**Reject an inactive-kernel-only switch.** The single config pins both
slots and recovery. Both loaders pin that config. Rewriting the inactive
slot first loses its verified fallback; rewriting either the shared config
or its loader first can invalidate the only boot path. The previous-kernel
menu entry shares the same root, not the previous package set.

**Recommend independent complete generations on new test media.** Each
needs its own verified loader, config, kernel, recovery and matching
system root/package state. Retain the old generation and user data;
stage into separate space, flush, read back and verify the entire set
before publishing a trial reference. The existing ESP cannot fit even a
second pair of loaders. Do not shrink recovery or repartition existing
disks to make room.

The [model](../tools/test-update-policy.py) checks both shared-file write
orders, replays each staging step twice and tests a bad member at each
position. Before publication the old generation must remain selectable;
after publication only a complete new set may be tried. This **assumes**
independent storage and a recoverable old-or-new selector. Firmware boot
order, torn selector writes, flush durability and root selection have
not been proved. 14.4E needs a reviewed storage/selector design before a
real backend can be qualified.

### Paired generation fixture

`test-update-generations.py` exercises 14.4E **on temporary host files**.
It uses the existing installation descriptor, decompressor, read-only
boot verifier, Herald database and desktop ownership checks. Supply
unsigned development ISOs with the `local-<16 hex>` kernel identity
and previously reviewed `SHA256SUMS` beside each ISO. These sums are
test inputs, **not** authentication. Each root contains its own package
database. The fixture checks both full-image digests and the package
record at selection and reopen; it never writes an input disk.

```sh
p=build/v2/power
d=build/v2/continuation
recovery=$p/pid-images/build/recovery-rootfs.img
python3 -B tools/test-update-generations.py "$p/final/server.iso" "$p/pid/server.iso" \
  --profile server --recovery "$recovery"
python3 -B tools/test-update-generations.py "$p/final/desktop.iso" "$d/pilot/desktop.iso" \
  --profile desktop --recovery "$recovery"
python3 -B tools/test-update-generations.py "$p/pid/desktop.iso" "$d/pilot/desktop.iso" \
  --profile desktop --recovery "$recovery" --same-kernel
```

Replay both staging orders, each member twice. An absent member, a
half-written file or the wrong complete bytes cannot replace the old
reference. Identical ESPs are valid in the same-kernel control only with
a different package database and root. Repeat publication and fallback,
reject stale attempts and require a new trial after fallback. This models
an old-or-new reference in a private directory. It does not update a
running installation or prove firmware behavior, user-data migration,
bootability after physical writes or real health attestation.

## D · Trial health

Proposed maximum: **two attempts**. Charge the attempt durably before
launch. A timeout, reset or no usable login consumes it. After two such
boots select the previous complete generation and retire the trial. No
clock-only or PID-only success. Count these observations together on
the same boot:

| Profile | Required evidence |
| --- | --- |
| Server | Authenticated login, post-exec shell readiness, successful interactive command. |
| Desktop | Authenticated login, compositor first frame, both panels ready, successful input round trip. |

Bind the confirmation to profile, generation and unique boot attempt.
Reject stale or duplicate evidence. Reset before durable confirmation
consumes the attempt; reset after it must retain the new generation.
This is a host model, not a live confirmation channel. Production needs
a trusted producer and a decision on unattended machines that may see
no login for legitimate reasons.

## F · Offline authorization

**Recommend explicit, separate authorization for an exact disk and
operation.** Unlock only makes encrypted bytes readable. It is not
administrator approval. A recovery boot or choice of a menu entry is
not approval either. The alternative of treating physical access or a
successful unlock as authorization would also leave plaintext disks
without a credential check.

| Missing prerequisite | Permitted observation | Refuse without writing |
| --- | --- | --- |
| Unique, stable target | List devices and geometry | Selection, repair and rollback writes |
| Unlock when encrypted | Public layout and unlock prompt | Reading protected content, replay, repair and rollback |
| Independent offline authorization | Report that authorization is unavailable | Every repair, replay or rollback action |
| Journal readiness | Report pending, unsupported or failed replay | Rollback and bitmap repair; replay requires its own approval |
| Verified complete generation | Report missing or mismatched assets | Selection, activation and rollback |

[Standalone Recovery](auth-admin-migration.md#standalone-recovery) lacks
that authorization design. These are proposed gates, **not** protections
claimed for its existing repair commands. Keep G/J/K blocked: no new
offline rollback writes, no hardware cut matrix or boot integration.

## H/I · UI and migrations

The [Settings handoff](lumen-settings-pass144.patch) is compiled only with
`-DSETTINGS_UPDATE_PREVIEW`. Search **updates** on the test desktop.
Each screen says **Simulation only**. Next example shows an independent
case, not a transition from refused to completed. Cancel and Esc discard
the preview; no helper, permission, service, or reboot is requested.
Normal builds have no preview entry point.

**Recommend no implicit conversion.** The policy model enumerates all
64 ordered pairs of profile × encryption × journal:

| Source → destination | Recommendation |
| --- | --- |
| Same profile, plaintext ext2 → unchanged | Same-kernel package candidate; only the installed server path was exercised here. |
| Same profile and unchanged encrypted ext2, plaintext ext3 or encrypted ext3 | Unqualified. Require a separate unlock/journal and rollback campaign. |
| Server → desktop, unchanged storage | Separate desktop package installation, not a release conversion. Retain storage qualification limits. |
| Desktop → server, or any encryption/journal change | Back up and reinstall. No automatic removal, rekey or root conversion. |
| Unknown profile/layout or incompatible boot chain | Block the operation. |

The alternative of converting a root while applying packages loses a
single well-defined rollback target. Retain the current
[journal limitations](v2-journal-root.md#scope-and-limits). No boot or
migration implementation is authorized by the model.

## Reproduction

Use Python 3.11+, the local matched x86-64 pair, the baseline kernel,
the cached pinned Limine archive, mtools, e2fsprogs, OpenSSL, GNU Make,
the x86-64 musl compiler and BearSSL, QEMU and OVMF. Choose **new** output
directories. The [installed test](../tools/test-update-compat.py) signs
only synthetic packages and an offline test index with an ephemeral key.
It replaces Herald only in its disposable installation. `OTHER_KERNEL`
is staged for refusal, never activated.

```sh
d=build/v2/power
python3 -B tools/test-update-policy.py
python3 -B tools/test-boot-assets.py --host-check
for profile in desktop server; do
  python3 -B tools/test-boot-assets.py --profile "$profile" \
    --esp "$d/pid/$profile.esp" --kernel "$d/pid/aegis-stripped.elf" \
    --recovery "$d/pid-images/build/recovery-rootfs.img"
done
gmake update-compat-test LIFECYCLE_SERVER="$d/pid/server.iso" \
  OTHER_KERNEL="$d/final/aegis-stripped.elf" STATIC_CC="$PWD/build/installer-dev/static" \
  OVMF_ARGS="--code $CODE --vars $VARS" SESSION_CAPTURES="--captures $d/checks/repeat-update"
python3 -B tools/test-settings.py "$d/preview/desktop.iso" \
  --update-preview --captures "$d/checks/repeat-preview"
```
