# LoricaOS v2 · Work plan for 14.3–15

[Roadmap](v2-roadmap.md) · [Session findings and fixtures](v2-sessions.md) ·
[Results by pass](v2-passes.md) · [Release hold](release-review.md)

This is the assignment index for the roadmap. **114 feature assignments and
six integration steps** are grouped by the outcome they verify. They are not
120 completed changes, a release commitment or a queue to run in order.
The [14.2J control](v2-connectivity.md#142j-qualification) is an unsigned
development build. Keep its bytes and the published inputs separate.

Each row names one owner, the results it needs and an observable finish.
IDs in the **Needs** column are prerequisites, not blanket permission to
edit those components. A dash means no listed predecessor. There are 22
such feature assignments, not 22 safe concurrent writers. The **nine
decisions** end with options and a recommendation for review, not automatic
approval to implement it. Record results and remaining gaps in the pass log.

## Wave 1

These six can proceed together. Keep test code in separate files and run
timing-sensitive guests separately. No production or kernel edit is needed
to collect the first evidence.

| ID | Owner and independent deliverable | Key follow-ups |
| --- | --- | --- |
| 14.3A1 | Console harness: [diskless logout regression](../tools/test-console-logins.py) and short control. | 14.3A2 |
| 14.6A | Vigil policy: [service outcomes and test cases](v2-sessions.md#vigil-policy); no second writer in PID 1. | 14.3A2, 14.3D1, 14.4D |
| 14.3A3 | Process lifecycle: [fork, spawn, exec and adoption](v2-sessions.md#process-ownership) and observations still needed. | 14.3A4, 14.3B3, 14.3B8 |
| 14.3B1 | Installation harness: [two test users on a disposable disk](../tools/session_accounts.py). | 14.3B2–B5, 14.3E5 |
| 14.3C1 | Launch inventory: [request, parent, window and reaper](v2-sessions.md#launch-routes), including Files. | 14.3A4, 14.3C2, 14.3D1 |
| 14.3E1 | Document model: [draft format and failure cases](v2-sessions.md#draft-record-proposal); no client writes. | 14.3E2 |

## Wave 2

The [new local pair and qualification results](v2-passes.md#143-wave-2)
are distinct from both the preserved 14.2J controls and release inputs.

| Assignment | Delivered | Next gate |
| --- | --- | --- |
| 14.3A2 | [Console turnover and bounded retry accounting](v2-sessions.md#vigil-policy) passed on both logout variants. | General backoff and service freshness remain 14.6C/F. |
| 14.3A4 | [Survivors, deadlines and final reapers](v2-sessions.md#survivor-policy) approved for Wave 3. | Qualify B8 before A5; no process sweeps. |
| 14.3B2 | [Installed A → B → A](v2-sessions.md#graphical-account-switching) exposed a display bind failure. A fresh socket for each login fixed it. | Repeat B3 on the secondary account and A6 for abnormal display loss. |
| 14.3C2 | [App, launch, connection and window keys](v2-app-lifecycle.md#identity) with synthetic examples. | C3/C8 need real spawn and wait evidence, including Files. |
| 14.3D1 | [Bounded diagnostic events](v2-app-lifecycle.md#failure-record-and-history) and privacy rules specified. | D2/D3 need a verified producer and measured failure/clean-close cases. |
| 14.3E2 | [Glyph draft storage](v2-sessions.md#draft-record-proposal), host faults and a two-account cold-boot library probe. | E3/E4 add recovery choices; E5 tests interruption in the actual clients. |

## Wave 3

Use the [Wave 3 pair](v2-passes.md#143-wave-3) and its matching
[client changes](v2-session-clients.patch). This is development evidence,
not sign-off for session isolation.

| Assignment | Implementation or check | Remaining boundary |
| --- | --- | --- |
| 14.3B3/B8 | [Installed console, Terminal and Quick Terminal](v2-sessions.md#installed-jobs-and-identity) for both accounts. Fixed interactive heredoc continuation. | Compare observed shell capabilities, not unobservable kernel state. |
| 14.3A5 | [Direct waits and survivor reproducer](v2-sessions.md#direct-waits-and-the-remaining-survivor). | Wave 3 alone cannot end adopted PTY jobs. Use the matched follow-up below. |
| 14.3A6/D5 | Bastion requires explicit startup and sign-out, and bounds failure paths. | Exercise hard compositor loss during lock and startup on matched media. |
| 14.3C3/C8/D2 | [Parent-local attempts and failure history](v2-app-lifecycle.md), including Files and first presentation. | No panel identity changes, Monitor import, generic force quit or wait attribution after adoption. |
| 14.3E3/E4/E5 | [Explicit private checkpoints](v2-sessions.md#explicit-client-checkpoints) and installed cold recovery. | No automatic retention policy or guest power cut inside publication. |
| 14.6C | [Monotonic bounded retry delays](v2-sessions.md#vigil-policy), stable daemon reset and negative startup controls. | Not general service readiness, freshness or health. |

## Login-scope follow-up

**14.3A5.** Approved Aegis and Vigil work for [supervised logins](v2-sessions.md#kernel-login-scopes).
Use the [matched development images](v2-passes.md#143-login-scopes) with
`login-scope-test`. Keep Wave 3 as a negative control.

**14.3D4/G1.** [Desktop recovery](v2-sessions.md#desktop-failure-recovery)
now covers startup faults, active use and lock. Use the fixed dock plus
three separate diskless probes. [Alternating logins](v2-sessions.md#alternating-session-endurance)
use a normal installable development image. See the
[pass record and read-only review](v2-passes.md#143-desktop-recovery-and-endurance)
before scaling up. The [local PID fix, power checks and G2 measurements](v2-passes.md#143-power-and-resources)
follow that review. [C5–C7 and E5](v2-passes.md#143-app-actions-and-publication)
now have local direct-child and installed publication evidence. Track the
[G3 guest runs](v2-passes.md#143-endurance-campaign) separately. No release approval.

### Shared ownership

- **Vigil:** one integrator for [`main.c`](../user/bin/vigil/main.c), including
  turnover, retries, readiness and shutdown. 14.3 owns the user-visible
  session and power outcomes; 14.6 owns general service policy.
- **Lumen and Bastion:** one writer for Lumen's launch, reap and power loop;
  one for Bastion's session/lock loop. Do not infer ownership from a title,
  UID or POSIX session ID alone. Aegis is a separate project; request approval
  before modifying kernel sources or tests. Driver work is separate.
- **Glyph:** use the matching 2.0.0 development tree, not 1.2.3. Coordinate
  changes to `lib/glyph/lumen_proto.h`, the [OS copy](../user/lib/glyph/lumen_proto.h),
  Lumen and all consumers together. Do not change the lockstep wire layout
  in one app. Keep draft I/O, shared dialogs and ordinary saves distinct.
- **Clients:** one writer per app. For the [16 staged apps](../tools/v2-apps.list),
  [replay the complete patch series](../tools/stage-v2-apps.py) in order.
  Review the owning repository or supply a new handoff patch, not edits to
  generated `build/` output. Files, Editor, Settings and System Monitor
  each have multiple consumers below.
- **Qualification:** one owner for the [VM helper](../tools/qemu_guest.py)
  and [installer entry point](../tools/test-installer.py). Use isolated
  fixtures, fresh serial offsets and private disks. Do not count a harness
  `quit` as a guest power transition. Record exact images, commands, result,
  exclusions and rollback. Never test on a user's disk.

## 14.3 Sessions, processes and recovery

40 assignments. Follow the whole lifetime from sign-in through logout or
loss of the display. A visible greeter proves neither job cleanup nor
isolation of the next account.

### 14.3A Ownership and lifetime

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.3A1 | Console harness | — | Reproduce missing prompt seven. Require fresh prompts and `vigictl status` through 12 exits and a working 13th login on a fixed image. |
| 14.3A2 | Vigil | 14.3A1, 14.6A | Separate authenticated turnover from failure accounting. Test logout after a failed command as well as `exit 0`; repeated broken starts must still exhaust a bounded allowance. |
| 14.3A3 | Process lifecycle | — | Map forked and spawned children, PTY jobs, grandchildren and final-thread exit to their group, session and eligible reaper. Flag IDs the guest cannot report. |
| 14.3A4 | Session policy | 14.3A3, 14.3C1 | **Decision:** for each app, job, detached helper and system service, specify owner, stop request, deadline, survivor rule and final reaper on logout and compositor loss. |
| 14.3A5 | Session teardown | 14.3A4, 14.3B2, 14.3B8 | Test disposable child trees against that policy; fix demonstrated handoff gaps. Account for every survivor and reap after A exits, B enters and Lumen fails. |
| 14.3A6 | Bastion | — | Test lock, retry, unlock, pipe loss and Lumen startup failure. Resume once only on valid unlock; bound every other outcome with at most one display owner. |

### 14.3B Accounts and job control

Start with [account provisioning](auth-admin-migration.md#account-provisioning),
[`useradd`](../user/bin/useradd/main.c), [job control](../tools/job_control.py)
and the [Settings handoff](lumen-settings-pass08.patch). Signing in to the
primary account is not blanket administrative authorization.

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.3B1 | Installer fixture | — | Install a primary and provision a secondary test user normally. Verify distinct UID/GID, directories, ownership and marker bytes after a cold boot. |
| 14.3B2 | Desktop sessions | 14.3B1 | Sign in A → B → A. Check each app's user, home, working directory, wallpaper/preferences and initial clipboard; A's saved choices must return. |
| 14.3B3 | Terminal harness | 14.3B1, 14.3A3 | Exercise the secondary user in console, Terminal and Quick Terminal. Check redirects, pipelines, heredocs, background completion and a working foreground job after cancellation. |
| 14.3B4 | Account tools | 14.3B1 | Inject failures between record writes and home creation. A retry must not duplicate records, overwrite an existing home or claim success after partial setup. |
| 14.3B5 | Settings | 14.3B1 | Show the signed-in account, home, login mode and scope of settings. Verify both users, absent fields and long names without granting new authority. |
| 14.3B6 | Account policy | 14.3B4 | **Decision:** distinguish disabling login from deleting data. Review active-user, last-administrator, missing/shared home and cancellation cases; default to retaining files. |
| 14.3B7 | Settings | 14.3B4, 14.3B5 | Connect creation to the approved helper. Test denial, cancellation, duplicate names and a new sign-in after restart. Removal is not covered by this approval. |
| 14.3B8 | Identity tests | 14.3A3 | Compare fresh children and same-process login exec for both identities. Verify the intended identity and authority at each transition, starting with [userland mocks](../user/tests/auth-migration/run.py). |

### 14.3C Application lifetime

Use Lumen `src/main.c` and `src/lumen_server.c`, Glyph's window protocol,
the [Files handoff](lumen-filemanager-pass07.patch) and the [desktop harness](../tools/test-desktop.py).
Process exit, socket closure, window removal and failure to respond are
different observations.

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.3C1 | Launch inventory | — | Compare direct invocation and Files opening a document. Trace the actual parent, client, windows, disconnect and wait status; mark lost associations. |
| 14.3C2 | Protocol | 14.3C1 | Separate app ID, launch instance and window ID. Replay title changes, duplicate titles, reconnects and PID reuse without guessing at ownership. |
| 14.3C3 | Lumen | 14.3C2 | Track owned launches through first window and final reap. Cover exit before connect, delayed window, second window and Setup. Do not add a competing wait loop. |
| 14.3C4 | Panels | 14.3C3 | Distinguish launch, focus, restore and new window. Verify same-title apps, rename, panel reconnect and logout without duplicate launches or stale indicators. |
| 14.3C5 | Window actions | 14.3C3 | Close one window or cooperatively quit the app. With two dirty windows, cancelling review must preserve edits; final close yields one exit. |
| 14.3C6 | Responsiveness | 14.3C2 | Define evidence and grace periods for idle, minimized, locked, slow, recovered, stalled and unknown clients. Do not infer a hang from visibility. |
| 14.3C7 | Window actions | 14.3C5, 14.3C6 | Offer Force Quit only for a verified current instance after a close opportunity. Test cancellation, a recovering client and a stale selection; affect only the intended instance. |
| 14.3C8 | Files | 14.3C2, 14.3D1 | Exercise Editor and Terminal launched by Files, including failed start and parent-first exit. Require one eligible reaper and at most one attributed failure event. |

### 14.3D Crashes and diagnostics

Build on Lumen `src/error_viewer.c`, the [Monitor handoff](lumen-sysmon-pass085.patch)
and [service failure test](../tools/test-monitor.py). That test alone does
not demonstrate application crash reporting.

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.3D1 | Diagnostics | 14.3C1, 14.6A | Define source, instance, status, time, severity, retention and clearing. Distinguish historical service failures, stale data and app events; exclude private content. |
| 14.3D2 | Lumen | 14.3C3, 14.3D1 | Report failed starts and abnormal exits once at the reaper; keep normal closes silent. Allow supported relaunches without restart loops. |
| 14.3D3 | Monitor | 14.3D2, 14.3C8 | Present app and service failures separately. Show one controlled failure of each kind, no event on clean close and only approved fields in copied diagnostics. |
| 14.3D4 | Desktop recovery | 14.3A5, 14.3D2, 14.6C, 14.3D5 | Exercise panel loss and Lumen failure during startup, use and lock. Require bounded recovery, one usable display owner, one panel pair and accounted children. |
| 14.3D5 | Bastion | 14.3A6, 14.3A4 | Return to a usable greeter after a recoverable error. Stop repeated failing startup with a clear result; never silently re-enter an ended session. |

### 14.3E Draft recovery

The [Editor](lumen-editor-pass07.patch) and [Calendar](v2-catalog-clients.patch)
already check for changed source bytes. Preserve those checks and the
[normal document workflow](../tools/document_guest.py).

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.3E1 | Draft format | — | Specify named and untitled records, ownership, integrity and lifetime. Model two users, duplicate names, bad records and interrupted saves. |
| 14.3E2 | Glyph | 14.3E1 | Stage complete generations separately from originals. Short writes, full disk, failed sync/rename and interruption must leave only valid drafts eligible. |
| 14.3E3 | Editor | 14.3E2 | Restore as unsaved content, defer or discard. Verify an external edit survives, Later reoffers the draft and a failed save retains it. |
| 14.3E4 | Calendar | 14.3E2 | Recover a pending note for its date. Keep other dates and newer external changes intact; exercise defer and discard. |
| 14.3E5 | Recovery harness | 14.3E3, 14.3E4, 14.3B1 | Interrupt before and after draft publication, then cold boot. Only the right user sees the last complete draft. Compare original and recovered bytes offline. |

### 14.3F Power transitions

The [power driver and coordination contract](v2-sessions.md#machine-power-transitions)
cover both commands and the two desktop entry points. The
[ordinary installer lifecycle](v2-pass13-reliability-fixes.md#filesystem)
still ends by stopping QEMU, not by exercising those paths.

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.3F1 | Vigil | 14.3A2, 14.6A | Distinguish requested stops, exits, escalation and final reaps. Test fast and stuck services under a global deadline; suppress respawn during shutdown. |
| 14.3F2 | VM harness | — | Distinguish guest shutdown, reset, monitor disconnect, timeout and host quit. Require a new boot witness for restart. Keep ordinary harness cleanup unchanged. |
| 14.3F3 | Lumen | 14.3C5, 14.3F2 | Use one confirmation owner per action. Cancel sends nothing; resolve two dirty documents, dispatch once and show failure with a retry path. |
| 14.3F4 | Power tests | 14.3F1 | Mock failure of the last filesystem barrier. A returned error cannot count as clean poweroff; one successful retry yields one completion. |
| 14.3F5 | Installed guests | 14.3F1, 14.3F2, 14.3F3, 14.3F4, 14.3D5 | Drive desktop and console power actions. Verify shutdown ordering, guest transition, intact files and a usable sign-in after the next boot. |

### 14.3G Endurance

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.3G1 | Session harness | 14.3A5, 14.3B3, 14.3C3 | Start with three alternating sessions. Reject missing reaps, stalled work, stale markers or old windows even with a success banner. |
| 14.3G2 | Session metrics | 14.3G1, 14.7C1 | Compare processes, descriptors and memory at matching login/greeter points. Declare warm-up and tolerance first; flag unexplained growth and missing counters. |
| 14.3G3 | Endurance | 14.3G2, 14.3D4, 14.3F5, 14.3E5, 14.3C7 | Scale to the [roadmap targets](v2-roadmap.md#session-endurance-targets) one dimension at a time. Parameterize worker and checker together, retain the 600 s control and verify disks offline. |

## 14.4 Updates and rollback

11 assignments. [Current behavior](installation.md#updates-and-recovery):
Herald can recover package files; [`lorica-update`](../user/bin/lorica-update/main.c)
compares the installed kernel and refuses a mismatch without writing the
EFI partition. Limine pins both padded slots and the loaders enroll the
configuration hash. **Keep that refusal throughout the fixture work.**
See [compatibility and boot fixtures, trial health and proposed decisions](v2-updates.md).
The [flushed package interruptions](v2-passes.md#144-package-interruptions)
exercise Herald inside a disposable guest. The [paired generation fixture](v2-updates.md#paired-generation-fixture)
uses real installation templates but a temporary host reference, not an
installed trial boot.
The C/F/I recommendations are not approvals. No new boot writer, recovery
authority or partition conversion is part of the local tests.

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.4A | Herald | — | Version the [transaction](../user/bin/herald/transaction.c) and compatibility metadata. Refuse unknown schemas, incompatible profiles and unsupported downgrades without mutation. |
| 14.4B | Boot packaging | — | Inventory both 3 MiB slots, configuration, loaders, recovery and space in the 8 MiB EFI partition. Reject missing, oversized or mismatched fixture assets without writing. |
| 14.4C | Boot policy | 14.4A, 14.4B | **Decision:** compare inactive-slot activation with a complete alternative boot entry. Every modeled interruption must leave a verified boot path. |
| 14.4D | Boot health | 14.4A, 14.6A | Define usable login for each profile, trial count and confirmation. Test no login, stale or duplicate confirmation and reset during confirmation. |
| 14.4E | Herald | 14.4C, 14.4D | Pair boot and package state in a test backend. Replay each step twice; allow only complete old or complete new sets. Retain [same-kernel controls](../tools/test-system-update.sh). |
| 14.4F | Recovery policy | — | **Decision:** separate disk unlock, [offline authorization](auth-admin-migration.md#standalone-recovery) and journal readiness. Define allowed operations and no-write refusal for each unavailable prerequisite. |
| 14.4G | Recovery harness | 14.4F, 14.4E | Exercise approved offline rollback on throwaway media. Check the other disk, user bytes, selected version, next login and exact refusal cases. |
| 14.4H | Settings | 14.4A, 14.4D | Show simulated pending, staged, refused, failed, completed and restart states without extra authority. Cancel changes nothing; never claim a blocked update completed. |
| 14.4I | Migration policy | — | **Decision:** list server/desktop, encryption and [journal](v2-journal-root.md) combinations. Identify supported moves, backup/reinstall and blocked changes; no implicit root conversion. |
| 14.4J | Qualification | 14.4E, 14.4G, 14.4I, 14.3F2 | Extend [catalog checkpoints](../tools/catalog_guest.py) to every durable write, flush and reboot boundary. Preserve user bytes and boot a coherent old or new system after each cut. |
| 14.4K | Boot integration | 14.4J, 14.4H | Only after design approval, integrate on separate development media. Show two genuinely different kernels, successful update, forced rollback and cold reopen. Retain refusal for unsupported inputs. |

## 14.5 Files and productivity

**[Stride](v2-stride.md)** extends [Afterglow](v2-afterglow.md#work-across-apps)
with previews, per-tab sort, cancellable transfers, limited home-directory
Trash and eight documents per Editor window. See [results and gaps](v2-passes.md#stride).
This is a preview of the policy in B3, not approval to ship it.

18 assignments. The staged Files client already navigates, copies trees,
maps extensions and accepts drops. Recursive failure can leave partial
work; deletion outside the supported Trash case is explicitly permanent.
Keep file operations in `lumen-filemanager`
`src/tree.c`, app UI in the owning `src/main.c`, shared dialogs in Glyph
and crash recovery in 14.3E. Use `test/tree_test.c` and Editor `test/model.c`.

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.5A1 | Files model | — | Separate path, history, selection and scroll state. Two independent models survive refresh, rename, vanished entries and partial listings. |
| 14.5A2 | Files UI | 14.5A1, 14.9D | Support tab switching, sorting and another view. Keep history and selected file independent at narrow and full widths. |
| 14.5B1 | Tree engine | — | Expose cancellation points and partial results. Interrupt recursive copy/move and fill a destination; preserve uncommitted sources and identify what changed. |
| 14.5B2 | Files UI | 14.5B1 | Display progress and conflict choices. Verify cancel, skip, rename and retry against actual source and destination trees. |
| 14.5B3 | Trash policy | 14.5B1 | **Decision:** define per-user/volume retention, original locations and permanent deletion. Model restore conflicts, missing media and full targets without silent unlink. |
| 14.5B4 | Trash | 14.5B3, 14.5B2 | Implement approved same-volume move and restore. Recover identical basenames after restart; confirm emptying separately and protect other users' items. |
| 14.5C1 | Folder search | 14.5A1 | Filter with scope, cancellation and partial-result warnings. Cover hidden names, empty results and more than 512 entries; return to the prior view. |
| 14.5C2 | Index policy | 14.5C1, 14.7A | **Decision:** compare cancellable scans with a bounded per-user index. Measure cost and staleness on generated data, including removed and inaccessible volumes. |
| 14.5C3 | Preview | 14.5A1 | Bound read-only previews. Reject oversized or unsupported data, ignore stale selections and return focus without a write or handler launch. |
| 14.5D | Associations | — | Check `.openwith`, built-in handlers, Video, reset, malformed mappings and missing apps. Verify per-user choices survive failed launches. |
| 14.5E1 | Editor model | 14.3E3 | Bound undo/redo memory and track the save point. Test UTF-8, CRLF, history branches and failed saves without losing dirty state. |
| 14.5E2 | Editor search | 14.5E1 | Implement literal find, navigation, wrap and replace. Check EOF, limits, cancellation and one-step undo of Replace All. |
| 14.5E3 | Editor UI | 14.5E1, 14.3C5 | Give two documents independent selection, history, original bytes and drafts. Close one or cancel Quit without losing the other. |
| 14.5F | Glyph dialogs | 14.9B | Add locations, filters and name checks. Verify identical keyboard/pointer selection, long paths, cancel and overwrite in two consumers. |
| 14.5G | Protocol | 14.3C2 | Specify focus, copy/cut, text and drag semantics together. Compare bytes across apps; reject stale or overlong payloads. A cancelled cut preserves the source. |
| 14.5H | Recent files | 14.3B2, 14.5F | Deduplicate successful opens/saves in a clearable per-user list. Hide inaccessible entries; cancellation and another login add nothing. |
| 14.5I | Archive helper | 14.5B1 | Prototype one format apart from package installation. Round-trip bytes, confine extraction to the destination and preserve unrelated files on errors or cancel. |
| 14.5J | Workflow tests | 14.5A2, 14.5B2, 14.5B4, 14.5C1, 14.5C3, 14.5D, 14.5E2, 14.5E3, 14.5F, 14.5G, 14.5H, 14.5I | Extend [Files → Editor → Terminal](../tools/document_guest.py) through cold reopen. Compare saved, cancelled, restored and failed operations byte-for-byte. Record exclusions. |

## 14.6 Vigil and services

11 assignments. Extend [Vigil](../user/bin/vigil/main.c),
[`vigictl`](../user/bin/vigictl/main.c) and the existing read-only Services
view. A process ID does not prove readiness or health. Keep the console
regression separate from general restart scheduling.

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.6A | Policy | — | Inventory modes, command-line gates, defaults, malformed policy, expected exits and retry outcomes. Supply a state table and test cases for the supervisor owner. |
| 14.6B1 | Dependencies | 14.6A | Plan optional dependencies after filtering. Test chain, diamond, missing/disabled unit and cycle; independent services still start. |
| 14.6B2 | Vigil | 14.6B1, 14.6C | Make readiness instance-specific and nonblocking. Cover timeouts, early death and late notification from an old instance without delaying unrelated work. |
| 14.6C | Vigil | 14.6A, 14.3A2 | Use a monotonic clock, bounded backoff and stable-run/reset rules. Prove delay, ceiling, retry count, failed launch and no respawn during shutdown. |
| 14.6D | Health model | 14.6A | Separate readiness, health and freshness. Expire old samples; no configured check means unknown, not healthy. |
| 14.6E | Service control | 14.6A | Model concurrent and duplicate commands. Two callers need distinct correct acknowledgements or explicit errors; never report undelivered work as done. |
| 14.6F | Reporting | 14.6A, 14.6C, 14.6D | Version status and bounded diagnostics. Old rows still parse, stale/partial data is visible, and failed publication never exposes a torn row. |
| 14.6G | Monitor | 14.6F, 14.3D3 | Show pending retry, exhaustion, historical error and unknown health separately. Keep read-only display and the existing copy test. |
| 14.6H | Activation policy | 14.6B2, 14.6E | **Decision:** select a real on-demand consumer. Model discovery, duplicate activation, removal, idle stop and whether a reload needs reboot. |
| 14.6I | Session services | 14.3A4, 14.6A | **Decision:** distinguish boot services, persistent panels and login helpers. A test helper must start once for A and not respawn as A after B signs in. |
| 14.6J | Vigil | 14.3F1, 14.6B2, 14.6I | Stop dependents first under one deadline. Check a stalled dependent, missing provider and concurrent restart with no late respawns. |

## 14.7 Resource pressure

**[Stride](v2-stride-performance.md)** adds desktop input-to-pixel samples
and a [six-client test](v2-desktop-pressure.md). These are controls for A
and F, not allocator fault tests or sustained low-memory qualification.

11 assignments. The [local Pass 13 repairs](v2-pass13-reliability-fixes.md)
are controls for stack reuse, shared mappings and real worker progress, not
low-memory qualification. `VmSize` measures virtual ranges, not resident
memory. In Aegis `kernel/fs/procfs.c`, `MemAvailable` currently mirrors
`MemFree`. Do not invent missing counters or stress the host.

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.7A | Baseline | — | Match images, CPUs and work at 2048, 1536, 1024, 512 and exploratory 256 MiB. Record boot, login, free pages, launch latency and unsupported rows. |
| 14.7B1 | Physical pages | 14.7A | Bound allocation-failure fixtures around `pmm_alloc_page`. Verify release, retry and progress of an independent worker without partial ownership. |
| 14.7B2 | Virtual memory | 14.7B1, 14.7C1 | Check partial heap, mmap, shared-memory and copy-on-write setup. Compare before/after counters and preserve unrelated mappings. |
| 14.7C1 | Accounting | — | Define units and sampling cost. Compare allocation, first touch, sharing and release. Show unavailable resident metrics as unknown, not zero. |
| 14.7C2 | Reclamation | 14.7C1, 14.7A | Compare warm and final page/extent counts across repeated fork, mapping, PTY and surface cycles. Distinguish reusable cache from growth. |
| 14.7D1 | Process limits | 14.7A, 14.3A3 | Measure available slots against Aegis `kernel/limits.h`. Check bounded refusal, reap every fixture child and launch a fresh app. |
| 14.7D2 | Descriptor limits | 14.7A | At the guest limit test open, duplication, partial pipe creation and close. A failed operation must not reduce capacity after release. |
| 14.7E | Workload | 14.7C2, 14.7B2 | Exercise [file and shared-memory workers](../user/bin/stresstest/main.c) together. Compare complete bytes; one injected failure must prevent a success banner. |
| 14.7F | Responsiveness | 14.7A, 14.7B2 | Measure [wakeups](../user/bin/schedverify/main.c) and input-to-frame delays. Compare median, p95, max and missed deadlines against predeclared budgets. |
| 14.7G | Qualification | 14.7C2, 14.7D1, 14.7D2, 14.7E, 14.7F, 14.7H | At supported tiers run the [600 s control](../tools/test-soak.py) and pressure cases. Require five progressing roles, panels, clock, clean joins and disk checks. 14.3G3 owns the hour run. |
| 14.7H | App feedback | 14.7C1, 14.7B2, 14.9C | Fail a save allocation. Preserve original and edits, show one actionable warning and clear it after recovery. |

## 14.8 Native development

12 assignments. The [self-host ISO](../tools/self-host-iso.sh) injects
host-built tools and a generated two-file program. Its [smoke test](../tools/self-host-test.sh)
looks for the program's marker. The separate [Milestone exercise](v2-platform.md)
builds on a host and installs in a guest. Record where each step actually ran.

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.8A | Toolchain | — | Inventory TinyCC, make, musl, headers, CRT and archives by origin, architecture and hash. Require private staging and explicit missing-input failures. |
| 14.8B | Sample | 14.8A | Replace generated sources with a checked-in project. Prove compile, link and run separately; an edited file changes output and a broken one cannot reuse a stale binary. |
| 14.8C | Edit loop | 14.8B | Create, edit, break and correct source in the guest. State which editor or shell operation did it; command-line editing is not a file editor. |
| 14.8D | Compiler | 14.8B | Probe headers, multiple objects, libc, dependencies, symbols and linkage. Record the first unsupported feature at each stage. |
| 14.8E | Diagnostics | 14.8D | Link diagnostics to the correct build. Show an intentional error at file and line, then the correction; label any host-side symbol lookup. |
| 14.8F | Userland | 14.8D | Rebuild a small tool such as [hostname](../user/bin/hostname/main.c) outside system paths. Match read-only output and exit status or isolate the missing dependency. |
| 14.8G | SDK | 14.8D | Compile and link `glyph/examples/milestone` in the guest against a staged SDK. Demonstrate a frame and saved action, or reduce the first blocker. |
| 14.8H | Packaging | 14.8G | Author a guest `.hpkg` and verify the exact unprivileged payload with the [host checker](../tools/sdk_package.py). Package creation is not authorization to install. |
| 14.8I | Catalog tests | 14.8H, 14.8C | Use the [isolated test catalog](../tools/test-catalog.py). Verify digest, install, launch, removal and preserved progress on reinstall. Identify where signing and indexing occurred. |
| 14.8J | Glyph | 14.8D, 14.8F | Compile a real source unit and test. Report object, archive and linked consumer separately; one unit is not a rebuilt SDK. |
| 14.8K | Lumen | 14.8J, 14.8G | Check required flags, assets and libraries, then a source unit and isolated link. Report the first blocker or guest-built bytes; do not replace the active compositor. |
| 14.8L | Kernel tools | 14.8D | Inventory the freestanding compiler, NASM, linker and configuration tools. Design an external probe. Claim a native kernel only after separate guest-build and boot evidence. |

## 14.9 Desktop interaction

**[Stride](v2-stride.md)** adds keyboard window and menu navigation,
additional display sizes and two app reviews ([everyday](v2-stride-everyday.md),
[catalog](v2-stride-catalog.md)). See the [interaction test](../tools/test-workspace.py).

**[Afterglow](v2-afterglow.md)** adds a [guest workflow](../tools/test-afterglow.py)
for the dock, window controls, resizing, switching and document handoff.
The [test record](v2-passes.md#afterglow) distinguishes whole workflows at
1280×800 from the narrower low- and high-resolution checks.

11 assignments. [Desktop captures](../tools/test-desktop.py) assume
1280×800. Use [design](../tools/test-design.py), [Settings](../tools/test-settings.py)
and [glass](../tools/glass_guest.py) checks for other states. A static image
alone does not establish focus, hit testing, command delivery or recovery.

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 14.9A | Glyph controls | — | Verify focus, reverse traversal, activation, disabled controls and pointer cancellation in two clients and both themes. |
| 14.9B | Glyph dialogs | 14.9A | Use keyboard-only Open/Save As at compact size. Check overwrite cancellation, visible error and retry focus in two consumers. |
| 14.9C | Theme | — | Declare contrast thresholds for semantic roles. Measure light/dark accents, opaque and glass backdrops; include a known failing pair. |
| 14.9D | Layout | — | Compare framebuffer, logical bounds and actual hit targets at 800×600, 1280×800 and a supported higher scale. Record clipping and unsupported cases. |
| 14.9E | Lumen | 14.9D | Exercise chrome, switching, minimize/restore, resize and snap. Verify focus, geometry and final pixels with motion enabled and reduced. |
| 14.9F | Applications | 14.9D | Verify filtering, paging, no matches, launch failure and Escape at two widths. A stale selection must never launch. |
| 14.9G1 | Shell menus | 14.9A | Switch between Files and Editor, invoke an action and reconnect. No stale command on dismissal or focus change; document keyboard alternatives. |
| 14.9G2 | Dock | 14.3C4, 14.9D | Test crowded targets, same-title windows and reconnect. Verify intended focus and no duplicate launch, not just [icon appearance](../tools/test-dock-icons.py). |
| 14.9H | Bastion | 14.3A6, 14.9D | Compare sign-in and lock in two themes and sizes. Check keyboard order, masking, pointer submission and retry focus with disposable identities. |
| 14.9I | Visual harness | — | Record inputs, geometry, preferences and action with each frame. Ignore changing clock pixels; reject a deliberately clipped control or wrong action. |
| 14.9J | Catalog review | 14.9I, 14.9B, 14.9C, 14.9E, 14.9F, 14.9G1, 14.9G2, 14.9H, 14.5J | Run the matrix across the [actual inventory](../tools/desktop_packages.py). Report exact images, per-client failures and exclusions before broad style changes. |

## 15 Integration and review

Six steps, separate from development. **15A chooses the required evidence
for each included outcome**; the task graph does not imply that every
experiment ships. Any omitted outcome must also be absent from public claims.
The [release review](release-review.md) remains authoritative.

| ID | Owner | Needs | Assignment and acceptance check |
| --- | --- | --- | --- |
| 15A | Integration | — | Record claims, owners, exact revisions, hashes, profiles, tests, exclusions and outstanding evidence. Distinguish source, build, boot, workflow and release. |
| 15B | Build | 15A | Rehearse clean Linux builds of both profiles. A candidate run requires approved scope, included feature evidence and published inputs without local overrides. |
| 15C | Provenance | 15B | Match both images, boot slots, SDK, packages and catalog to reviewed inputs. Reject a mismatched fixture with the [checker](../tools/check-release.py); retain compile logs for static linkage. |
| 15D | CI | 15A | Map [checks](../.github/workflows/build.yml) to claims. Prove negative cases fail the correct lane; no test job publishes. |
| 15E | Acceptance | 15B, 15C, 15D | Rehearse live and installed journeys on those exact bytes, including restart, recovery and update. Block on missing or mixed evidence. |
| 15F | Human operators | 15E | Require an [independent walkthrough](v2-release.md#independent-walkthrough-still-required), staged delivery and rollback review, named operators and explicit approval of version, hashes and targets. **Not a deployment task.** |
