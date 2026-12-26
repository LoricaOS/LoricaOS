# LoricaOS v2 preparation

**Proposal, not a release announcement.** Keep the separate repositories.
Make them deliver one tested system. The first milestone is a clean build that
behaves like the desktop and installer previews, without any locally substituted
binaries. The second is an installation that survives everyday use and an
update. Visual polish belongs in both milestones.

**Proposed v2 promise:** a person can install LoricaOS, sign in, do real work,
restart, update and recover without losing their files or needing a development
checkout. Make x86-64 UEFI desktop and console server the first reference
profiles. Qualify additional targets independently. Keep the public maturity
warning until the evidence supports changing it.

**Aegis integration is active.** Keep kernel and OS builds separate. For a
kernel-dependent change, record the source revision, artifact hash and
affected workflows. Test the candidate on both live and installed systems
before proposing a new release pin. Keep hardware bring-up and independent
review work separate from desktop qualification.

## Start here

| Milestone | Passes | What it demonstrates |
| --- | --- | --- |
| Reproducible preview | 00 → 01 | A clean image runs the exact desktop stack being reviewed. |
| Installed system | 02 and 03 → 04 | Sessions, package delivery, setup and recovery work together. |
| Daily desktop | 05 → 06, 07, 07.5, 08, 08.5, 09 | One design system survives real user workflows. |
| Qualification and review | 10 → 11 | Establish which targets have evidence and which are blocked. |
| Release convergence | 12 | Build and verify the same versioned desktop on both sides of the installer. |
| Performance and footprint | 13 | Reduce live boot time and media size without dropping desktop packages or installing live state. |
| Storage and connectivity | 14.1 → 14.2J | Verify persistent storage, recovery, network selection and failover on development media. |
| Everyday use | [14.3–14.9](v2-work-plan.md) | Keep sessions usable, preserve work and recover from failure across the desktop and server. |
| Release candidate | [15](v2-work-plan.md#15-integration-and-review) | Requalify the agreed scope on clean distribution inputs before an independent review. |

**Current desktop checkpoint: [Stride](v2-stride.md), a combined
14.5, 14.7 and 14.9 preview.** See the [guest results](v2-passes.md#stride)
and [performance comparison](v2-stride-performance.md). Keep
[Afterglow](v2-afterglow.md) as the previous design and timing control.
The [14.3 endurance campaign](v2-passes.md#143-endurance-campaign)
and [14.4 package interruptions](v2-passes.md#144-package-interruptions)
used different inputs; their results do not qualify this image. Keep the
[Wave 3 survivor reproducer](v2-passes.md#143-wave-3), the
[Wave 2 pair](v2-passes.md#143-wave-2) and the
[14.2J controls](v2-connectivity.md#142j-qualification) for comparison.

Use the [full v2 rehearsal](desktop-distribution.md#v2-rehearsal) for current development builds.
**Hold stable publication.** The [public walkthrough](getting-started.md)
stays on 1.6.2. The [browser demo handoff](website/README.md) defaults to
2.0.0 Alpha 1 and keeps 1.6.2 selectable. The [preview guide](v2-release.md) uses the
same Pass 10 x86-64 images. Their kernel metadata, package payloads and
catalog cannot be promoted as a distribution. The [release checklist](release-review.md)
records what to recheck, who must sign off and how to roll back.

Keep [platform results](v2-passes.md#10--platform-qualification) separate:
ARM64 still fails the filesystem check and Pi 5 is build-only.
Repeat the [14.2J routed checks](v2-connectivity.md#142j-qualification)
and [14.2I adapter checks](v2-connectivity.md#142i-qualification) on
release inputs and keep [physical devices](v2-passes.md#hardware-follow-up)
on the pre-release checklist.
The app handoffs and versioned SDK still need upstream review and release.
Ship the new Bastion and Lumen together. In-place kernel replacement,
standalone recovery, the public feed, clean Linux builds of the whole OS,
coordinated releases and ARM64 qualification remain open.

These are dependencies, not a single queue. After 00, start 01, 02 and the
catalog work in 03 in parallel. Begin 05 with a small client after 01; don't
block design work on update infrastructure. Start recording target results and
docs as each pass lands. Treat a successful preview as evidence for its
exact inputs, not a sign-off for subsequent releases.

### What the inventory says

Snapshot at LoricaOS `b302c30`, before local preview edits. GitHub release
state, source branches, the OS lock and locally built images answer different
questions. Refresh these facts before choosing a release.

| Observation | Why it changes the order |
| --- | --- |
| The latest published OS release was [1.6.2](https://github.com/LoricaOS/LoricaOS/releases/tag/v1.6.2). `VERSION` and a tag say 1.7.0; the [changelog](../CHANGELOG.md) calls it unreleased. The x86 jobs on [main](https://github.com/LoricaOS/LoricaOS/actions/runs/42759554630) and [the tag](https://github.com/LoricaOS/LoricaOS/actions/runs/42759556989) were cancelled. | Don't infer a tested release from a tag or a cancellation. Establish a baseline before moving pins. |
| All 18 [desktop pins](../tools/components.list) have named `.hpkg` assets. Their tagged sources declare Glyph 1.0.0 (2), 1.2.0 (13), 1.2.2 (2) and 1.2.3 (1). Seven default branches differ from their tags. | Test the packages people receive. Differences are not automatically defects or reasons to bump everything. |
| The [1.2.2](https://github.com/LoricaOS/glyph/blob/v1.2.2/lib/glyph/lumen_proto.h) and [1.2.3](https://github.com/LoricaOS/glyph/blob/v1.2.3/lib/glyph/lumen_proto.h) menu layouts differ under the same protocol version. The preview needed a rebuilt shell. | Test both directions: an app publishing a menu and the panel receiving and invoking it. |
| At the baseline, parity checked declared names. Both batch lists omitted `lumen-shell` and `lumen-video`; x86 also omitted `lumen-dbg`. ARM image assembly could skip failed apps. | [Pass 03](desktop-distribution.md) derives the builds from the lock and compares actual payloads. |
| The [checked-in package index](https://github.com/LoricaOS/herald-repo/tree/e5fbad24aa3543b96bc0038a8e6a2b0d847dbab2/dists/stable/main) shows only x86-64. The [configured feed](../rootfs/etc/herald/sources.list) returned HTTP 530 from the survey environment. | Verify the live service independently. The Git tree is not proof of what clients can install. |

Refresh the second row with `python3 tools/desktop-cohort.py` (authenticated
`gh`; add `--json` for full commit IDs). This reads tag metadata, not package
bytes. A missing tag, toolkit declaration or named asset gives a nonzero exit;
branch differences alone do not. The seven differences were `lumen`,
`lumen-shell`, `lumen-applications-menu`, `lumen-dbg`, `lumen-settings`,
`lumen-filemanager` and `lumen-netman`. Five of those still had the same
component `VERSION` as the pin. Review the actual changes before promotion.

## Passes

Repository names below are under [LoricaOS](https://github.com/LoricaOS).
Paths are in the OS tree unless otherwise noted. Each pass ends in a
demonstration, not a count of closed tickets.

### 00 · Establish the release baseline

**LoricaOS, coreutils, glyph, lumen.** Record the last public image, current
source and local preview separately. Capture exact inputs, toolchain, profile,
artifact digests, build logs and test results for each candidate. Distinguish
CI validation images from distribution builds. Inventory the 56 coreutils
entries and test-only binaries in [rootfs.manifest](../rootfs.manifest);
decide what belongs in base, development, diagnostics and optional packages.
Map external inputs such as musl, Limine, BearSSL, curl, FFmpeg and Rune.

**Exit:** build both reference images from clean inputs, explain any delta
from the previews, and keep a known-good comparison image. Record boot time,
idle resource use, first window, package size and install time on a named
test machine. Report missing measurements instead of inventing targets.

### 01 · Make the desktop components work as a set

**glyph, lumen, lumen-shell, lumen-dbg, LoricaOS.** First repair the existing
menu path, not the entire toolkit. `lumen` 1.3.1 accepts older app menus, but
the pinned shell expects 4,360 bytes where the compositor sends 2,504.
Rebuild against one agreed layout, test existing apps, then define how
future message sizes and optional features are negotiated. Reconcile the
installer's in-tree `user/lib/glyph` with the external toolkit. Keep the
diagnostic probe test-only at runtime.

**Exit:** a clean candidate reaches greeter, compositor, panel and dock.
Launch Files, use a File menu command, switch to Editor, use its menu, snap,
minimize and restore. Repeat with an older client and a current client. A
deliberately unsupported combination must report incompatibility rather than
hang. Keep [the greeter smoke test](../tools/ostest.sh), but add this as a
separate integration check before proposing new package pins.

### 02 · Make sessions and the console dependable

**LoricaOS, Aegis, coreutils, glyph, bastion, lumen-terminal, lumen.** Follow Vigil,
login, `stsh`, `/bin/sh`, the PTY and core utilities through console, regular
Terminal and Quick Terminal. Reproduce the preview's foreground process-group
warnings before changing anything. Align graphical and text account behavior
with the [userland migration](auth-admin-migration.md). Check primary and
secondary users, home ownership, working directory, cancellation and logout.
Keep [interactive SSH](tinyssh-strict-aegis.md) marked unsupported until a
real session works; a listening daemon isn't enough.

**Exit:** both users can run pipelines, redirects, heredocs and background
jobs, interrupt a foreground job and regain a working prompt on all three
surfaces. Restart a failed service and find its diagnostic. A text-only
installation must remain usable without any desktop process.

### 03 · Make what ships match what updates

**LoricaOS (Herald), chancery, herald-repo, all component packagers.** Separate
the default desktop set from catalog extras. Derive required package lists
from `components.list` instead of parallel handwritten lists. Check actual
output paths, architectures, versions, payload fingerprints, required service
definitions and package ownership. Fail on missing required output. Verify
the configured catalog and document who publishes and rolls it back.
Coordinate versioned releases; never replace the bytes behind an old tag.

**Exit:** from an isolated staging catalog, install the desktop meta-package
on a console image, compare it with the desktop ISO, install and remove an
optional app, interrupt an update and recover. Explain intentional profile
differences. Document whether each prior release supports in-place upgrade
or requires backup and reinstall; respect the [Herald state transition](../README.md#herald-state).

### 04 · Own the entire installed lifecycle

**LoricaOS, bastion, lumen.** Take [Setup](installation.md) from development
preview to a tested distribution image. Cover graphical and console setup,
plain and encrypted systems, cancellation, multi-disk selection, first and
second boot, changing a login password and preserving a user document across
an update. Show the UEFI requirement, current filesystem ceiling, and separate
boot-unlock behavior before erasure. Treat standalone recovery as a distinct
product decision, not as a successful install test.

**Exit:** [the disposable-disk suite](../tools/test-installer.py) passes the
four reference scenarios on built artifacts. Independently verify a non-target
disk is unchanged, data survives another reboot, live state is absent, and a
failed update has a demonstrated route back. Keep unsupported recovery paths
out of release claims.

### 05 · Build the Glyph design system with one real client

**glyph, lumen, lumen-calculator, GUI Setup.** Establish typography, text
measurement and Unicode coverage, spacing, icons, alpha, focus order, contrast,
scale and reduced motion. Build controls with loading, empty, disabled, error
and keyboard states. Prove them in Calculator and one installer form before
converting the shell. Share behaviors, not just colors.

**Exit:** a keyboard-only user completes both flows in light and dark themes,
including errors and long strings. Capture 800×600, 1280×800 and a scaled
high-resolution case. Check bounds, fitting and frame cost against pass 00.
Document what text input and scripts are actually supported.

### 06 · Make the desktop feel like one place

**bastion, lumen, lumen-shell, citadel-dock, lumen-applications-menu, lumen-run.**
Carry the visual identity from sign-in and lock through the desktop. Keep
window management in Lumen, panels in their clients. Give overview, Run and
the application grid one registry and consistent search results. Make
notifications, status menus and running indicators useful before adding more
effects. Measure animation, drag and idle cost on the software renderer.

**Exit:** log in, launch with mouse and keyboard, tile two windows, switch
focus, act on a notification, lock, resume and sign out. Repeat with motion
off. The shell must remain responsive after panel restart, and installed
systems must not offer live-only actions.

### 07 · Finish a real document workflow

**lumen-filemanager, lumen-editor, lumen-terminal, glyph.** Use Files → Editor
→ Terminal as the reference workflow. Support shared open/save dialogs,
associations, clipboard and drag-and-drop; handle long paths, conflicting
copies, failed saves and unsaved changes. Verify what the released Files
package supports before promising the recursive operations on its branch.

**Exit:** create a folder, edit and save a document, copy it, rename it, open
its directory in Terminal and reopen after logout. Cancel an overwrite and
simulate a full destination. Compare bytes and verify the original survives.

### 08 · Settings

**lumen-settings, glyph, lumen, lumen-shell, citadel-dock, desktop clients.**
Organize settings around tasks. Offer search, keyboard access, previews and
controls for personal preferences. Distinguish preferences from system policy
and measured status. Show failed saves and remove placeholder controls.

**Exit:** see a change in the open app, dock and menu bar, then reopen Settings,
sign in again and cold-boot an installed system. Check separate home directories.
Repeat on distribution builds with two real accounts before release.

### 08.5 · Networking and diagnostics

**lumen-netman, lumen-sysmon, lumen-shell, lumen-settings, LoricaOS services.**
Give each status value one owner. Distinguish unavailable hardware, offline,
connecting and failed. Label measured resource values accurately. Link
Settings summaries to the relevant diagnostic views.

**Exit:** compare the panel, Settings, Network Manager and console in offline
and connected cases. Diagnose a failed service without a serial log.

### 09 · Polish the rest of the catalog

**lumen-imageviewer, lumen-tunes, lumen-video, lumen-calendar, lumen-calculator,
lumen-feeds, lumen-2048, lumen-snake, lumen-minesweeper.** Share loading,
playback, volume, file-opening and error states where appropriate. Test
audio/video sync and unavailable devices. Cover calendar persistence, date
boundaries, calculator keyboard input and an offline Feeds refresh. Keep
Feeds and the three games optional; use them to test the third-party app path.

**Exit:** every default app launches without arguments and closes cleanly.
Media opens from Files, responds during loading and handles bad input. Notes
survive restart. Install, launch, remove and reinstall optional apps through
Herald without rebuilding the image.

### 10 · Qualify platforms and the developer path

**LoricaOS, lsa, coreutils, glyph, component build workflows.** Track desktop,
server, microVM, Linux-hosted LSA, ARM64 and Pi 5 separately. A build is not
a boot, and a microVM bundle is not the LSA distribution. Record each target's
actual test environment and support level. Keep board-dependent checks
separate. Consolidate the shared build recipe found in 21 component workflows;
keep explicit exceptions such as Video's FFmpeg build. Document a reproducible
SDK sample, packaging, toolchain and debug loop. Treat Lantern and self-hosting
as optional until the normal installation path works.

**Exit:** a new contributor builds and installs one sample app from documented
inputs. Each supported target has a boot, useful workload, persistence and
restart result. For LSA include host command exit status and file transfer.
Repeat the [adapter matrix](v2-passes.md#085--networking) and qualify physical
Ethernet and Wi-Fi independently before making networking support claims.
Report untested hardware as untested; don't imply support from source parity.

### 11 · Publish only what the candidate demonstrates

**docs, org-landing-page, com-landing-page, LoricaOS, herald-repo.** Update
getting started, screenshots, hardware matrix, upgrade and recovery notes
from the same candidate. The [browser demo](https://github.com/LoricaOS/org-landing-page/tree/a9dfeb4e4eaad9efcd28bd6487ba3fcb4ce8cca1/try)
was pinned to 1.6.2: keep it labeled or explicitly requalify the new image,
download size, cold boot, keyboard input, stop and reboot. Separate available
features from commercial plans.

**Exit:** someone outside the development team follows the published steps
from a clean machine. The website, release assets, checksums, catalog and
in-system version agree. Compare performance and accessibility with pass 00,
publish known limitations, name a rollback owner and get explicit release
approval. No platform inherits another platform's pass.

### 12 · Release convergence

**LoricaOS, Glyph and the desktop repositories.** Rebuild the whole set
against protocol 2. Check the actual SDK, packages, live roots, installation
templates and EFI slots together. The [unsigned rehearsal](v2-passes.md#12--release-convergence)
is a development check, not a substitute for the published artifacts.

**Exit:** clean Linux builds using the reviewed published lock and no
substitutions pass the same live and installed workflows. Verify the signed
catalog against the exact media, and retain the release manifest.

### 13 · Performance and footprint

**LoricaOS.** Compare the same Pass 12 package set and published kernel on
the same QEMU machine. Keep diagnostics out of normal media. Preserve the
independent factory snapshot, installed disk layout and boot checks.

**Exit:** record sizes, repeated live readiness, host idle samples, visible
Files launch and the cost of Setup. Verify both live roots and both factory
images, boot both profiles and repeat disposable-disk installation and sign-in.
Keep the Pass 12 pair intact for comparison. This is not release approval.

**[Second Pass 13](v2-passes.md#second-pass-13).** Compare against the
verified first Pass 13 images, not the original Pass 12 pair. Keep both
earlier pairs intact. Include pre-kernel timings, window workloads,
encrypted Setup, and a full graphical soak with clock and worker evidence.
Keep release qualification separate from the local performance result.

### 14 · Feature expansion and regression testing

Start with [14.1 · Storage](v2-storage.md),
[14.1B · Volume management](v2-volumes.md) and
[14.1C · Journaling and modern data volumes](v2-journal.md), followed by
[14.1D · Experimental journaled root](v2-journal-root.md) and
[14.1E · Disk Utility and storage qualification](v2-disk-utility.md). Move the writable
root, installer, recovery tools and image verifier together. Qualify new
formats independently; ext2 compatibility does not imply journal replay.
Exercise each feature before the system-wide optimization and stress pass.

**[14.2 · Networking and connectivity](v2-connectivity.md).** The desktop
and server now share persistent IPv4 configuration.

**[14.2I · Aegis networking](v2-connectivity.md#142i-qualification).** Live
carrier reporting, automatic lease recovery, default VirtIO MSI-X transfers
and VMXNET3 bursts passed on local QEMU media. Wireless disconnect is
implemented and tested offline. This check used local-only networks.
Neither carrier nor IPv4 proves internet access.

**[14.2J · Routing and persistence](v2-connectivity.md#142j-qualification).**
Two routed IPv4 LANs, default selection, failover, DNS, time and transfers
passed an isolated QEMU exercise. Encrypted Wi-Fi preferences and reconnect
were exercised offline. Real hardware, roaming and concurrent AX200/wired
operation remain separate driver work.

### 14.3–14.9 · Everyday use

The [work plan](v2-work-plan.md) breaks these passes into **114 assignments**
with stable IDs, owners, prerequisites and acceptance checks. These are
proposed outcomes, not release claims. Keep the 14.2J media as controls.
Driver development and hardware qualification stay separate.

| Pass | Work | Starting point and next demonstration |
| --- | ---: | --- |
| [14.3 · Sessions, processes and recovery](v2-work-plan.md#143-sessions-processes-and-recovery) | 40 | Separate console turnover from service failure. Prove installed user switching, job ownership, draft recovery and guest-initiated power transitions. |
| [14.4 · Updates and rollback](v2-work-plan.md#144-updates-and-rollback) | 11 | Herald can roll back package files, not a whole boot chain. Keep [different-kernel refusal](installation.md#updates-and-recovery) until interrupted trials recover a matching kernel, boot assets and userland. |
| [14.5 · Files and productivity](v2-work-plan.md#145-files-and-productivity) | 18 | Development Files already has history, recursive operations and Open With. Test cancellation, conflicts, Trash, richer editing and cross-app transfers against exact saved bytes. |
| [14.6 · Vigil and services](v2-work-plan.md#146-vigil-and-services) | 11 | Extend the existing supervisor and [Monitor diagnostics](v2-passes.md#085--diagnostics). Distinguish running, ready and healthy; bound retries and stop dependents first. |
| [14.7 · Resource pressure](v2-work-plan.md#147-resource-pressure) | 11 | Preserve the [Pass 13 progress checks](v2-pass13-reliability-fixes.md#graphical-soak). Vary guest RAM, prove resource reuse after failure and measure input latency as well as worker progress. |
| [14.8 · Native development](v2-work-plan.md#148-native-development) | 12 | Separate the injected TinyCC/make sample from the [host-built SDK app](v2-platform.md#build-your-first-app). Edit, compile, package and reinstall guest-built code before claiming self-hosting. |
| [14.9 · Desktop interaction](v2-work-plan.md#149-desktop-interaction) | 11 | Check keyboard and pointer outcomes, focus, scaling, contrast, motion and feedback in actual clients. Pair each visual comparison with a working action. |

**Keep the session components together.** `login` replaces itself with the
shell; Bastion waits for Lumen and ends with it. The new [Vigil policies](v2-sessions.md#vigil-policy)
distinguish session turnover from failed starts. Deploy the greeter,
compositor, capability files and supervisor as a matched set. A working
greeter is not proof that background jobs stopped.

| 14.3 group | Work | Handoff |
| --- | ---: | --- |
| [A · Ownership and lifetime](v2-work-plan.md#143a-ownership-and-lifetime) | 6 | Test login turnover, parentage, lock handoff and cleanup before defining exceptions for detached work. |
| [B · Accounts and job control](v2-work-plan.md#143b-accounts-and-job-control) | 8 | Use two installed accounts, independent homes and preferences, and all three terminal surfaces. |
| [C · Application lifetime](v2-work-plan.md#143c-application-lifetime) | 8 | Files can launch and reap clients itself. Distinguish the app, process, connection and window before adding Quit or Force Quit. |
| [D · Crashes and diagnostics](v2-work-plan.md#143d-crashes-and-diagnostics) | 5 | Attribute each failure once, recover panels and return to a usable greeter after compositor loss. |
| [E · Draft recovery](v2-work-plan.md#143e-draft-recovery) | 5 | Cooperative unsaved-window review is not crash recovery. Restore Editor and Calendar drafts without replacing originals. |
| [F · Power transitions](v2-work-plan.md#143f-power-transitions) | 5 | Verify confirmation, cancellation, service stops, final sync and the guest outcome. Stopping QEMU is not a shutdown test. |
| [G · Endurance](v2-work-plan.md#143g-endurance) | 3 | Measure actual progress, child reaps and resources returned at repeated session boundaries. |

#### Session endurance targets

**14.3G3 exit:** run short scenarios before scaling up. Target **100 sign-outs,
50 account switches, 100 lock/unlock cycles, 1,000 app cycles, 50 panel
recoveries, repeated compositor recovery, 20 installed restarts and one hour
of graphical work**. Include terminal jobs, interrupted drafts, concurrent-app
limits and offline filesystem checks. Report actual counts, failures and
exclusions. The [x86-64 QEMU campaign](v2-passes.md#143-endurance-campaign)
met the numerical targets in separate development runs, including
[100 installed sessions and the hour workload](v2-passes.md#remote-endurance-reruns).
This is not release-candidate or hardware qualification.

### 15 · Release candidate integration and qualification

Use the [six integration and review steps](v2-work-plan.md#15-integration-and-review)
to choose the claims and exact inputs, rehearse clean builds, check provenance,
separate CI evidence by scope and repeat installed journeys. Reconcile component
versions and app patches before the real candidate run. A deferred feature
must also be removed from the claims. The last step is independent human
review and explicit [release approval](release-review.md), not an automated
publication task.

## How to run a pass

Open one tracking item for a **user outcome**. Link the small per-repo changes
in dependency order. Keep a short record: exact inputs → test environment →
steps → observed result → remaining gap → rollback. Distinguish *source only*,
*built*, *booted*, *workflow passed* and *released*. Never promote a preview
screenshot or an untested branch to release evidence.

**Next engineering review:** compare the [instance-specific action limits](v2-app-lifecycle.md#close-quit-and-unanswered-requests)
with the [endurance evidence](v2-passes.md#143-endurance-campaign). Review the
[boot and rollback choices](v2-updates.md) before implementing a writer.
Do not grant general process control to applications or sweep by UID.
Review draft retention before automatic writes. Keep panel identity and
Monitor integration separate from [parent-local tracking](v2-app-lifecycle.md).

**Release review:** agree on the release set, version and named operators.
Reconcile the kernel and component changes before rebuilding with published
pins. Repeat [job control](../tools/test-job-control.py) for an installed
secondary user, verify the served catalog from a second network and arrange
the independent walkthrough. Append results to the [pass log](v2-passes.md).
