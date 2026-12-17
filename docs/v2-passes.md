# LoricaOS v2 · Pass log

[Roadmap](v2-roadmap.md) · Record what ran, on which bytes, and what is
still open. Append a checkpoint when a pass changes state. A successful
local experiment is not a released fix.

| Pass | State | Next decision or test |
| --- | --- | --- |
| 00 · Baseline | Partial: verified release media and desktop payloads; measured previews | Build both full profiles on clean x86-64 Linux. |
| 01 · Desktop | Source builds and menu round trips passed; published pins still fail | Coordinate release versions and repeat with no overrides. |
| 02 · Sessions | Console, Terminal and Quick Terminal tested on live and installed previews | Repeat with a second user, logout and service restart. |
| 03 · Distribution | x86-64 offline staging workflow passed; both catalog builds compared | Live feed returned HTTP 530. Confirm release ownership and test delivery. |
| 04 · Installed lifecycle | All four [Setup](installation.md) scenarios and both offline update cases passed on x86-64 previews | Repeat on distribution builds. Keep kernel-changing releases and standalone recovery separate. |
| 05 · Glyph | Six keyboard/visual cases passed on local Calculator and Setup builds | Apply the Calculator patch upstream and coordinate a versioned SDK. |
| 06 · Bastion and the desktop | Local sign-in → workspace → lock → resume → sign-out passed with motion on and off | Coordinate Bastion, Lumen, panels and the new SDK; repeat on distribution builds. |
| 07 · Documents | Local x86-64 live and installed workflows passed; host short-write and ENOSPC checks passed | Review three client patches and the coordinated Glyph/Lumen changes. Follow up on `cat` output to PTYs. |
| 07.5 · Materials | Full glass passed in dark and light x86-64 previews, including optional app checks | Review the client handoff and ship the matching compositor before material-aware clients. |
| 08 · Settings | Both x86-64 themes passed at three sizes; installed Light preference survived a cold boot | Review the Settings and client patches with the matching SDK, Lumen and panels. |
| 08.5 · Networking and diagnostics | Complete for the local x86-64 desktop preview; [service failure diagnosed without serial](#085--diagnostics) | Before release, investigate VirtIO timeouts and VMXNET3 warnings and qualify physical devices separately. |
| 09 · Catalog | Local x86-64 desktop workflows passed; four optional apps cycled through Herald | Review the ten-client handoff and verify media on physical hardware. |
| 10 · Platform qualification | Local x86-64 references, microVM, developer workflow and LSA on QEMU exercised; ARM64 disk check failed | [Reproduce](v2-platform.md). Keep ARM64 experimental and Pi 5 unqualified. |
| 11 · Release preparation | [Hold](#11--release-preparation): public 1.6.2 rechecked; previews fail distribution checks | [Release checklist](release-review.md): resolve pins and feed, then independent installation, named owners and explicit approval. |
| Website · follow-up | [Local site review](#website--follow-up) including two browser boots | Review in the three site repositories. Publication remains separate. |
| 12 · Release convergence | [Unsigned x86-64 rehearsal](#12--release-convergence) passed live and installed workflows on published Aegis | Integrate the 16 app handoffs, reconcile Aegis and requalify against published inputs. |
| 13 · Performance and footprint | [First pair](#13--performance-and-footprint) preserved; [second pass](#second-pass-13) local only | Requalify the extended filesystem and stress tests before promotion. |
| 14.2 · Connectivity | [Local installed profiles and recovery passed](v2-connectivity.md#142-baseline); the original adapter matrices did not | Retained for comparison with 14.2I. |
| 14.2I · Aegis networking | [Both adapter matrices, panel transitions and installed recovery passed](v2-connectivity.md#142i-qualification) | Verify physical Ethernet and AX200; repeat on release inputs. |
| 14.2J · Routing and persistence | [Dual IPv4, routed DNS/SNTP and HTTP passed in QEMU](v2-connectivity.md#142j-qualification) | Wi-Fi unlock and reconnect tested offline; roaming deferred. |
| 14.3 · Sessions | [App actions and draft publication](#143-app-actions-and-publication) passed on the local x86-64 desktop | [Endurance](#143-endurance-campaign) is a separate qualification. |
| 14.4 · Updates | [Compatibility](#144-update-fixtures) and [package interruption](#144-package-interruptions) fixtures | Review generation storage, boot selection and offline authorization. No boot-chain writes. |

## 00 · What actually shipped

**Inputs.** LoricaOS base `b302c30` (source version 1.7.0), Lumen base
`68a1ff8`, both with local worktree changes. The public comparison is
[v1.6.2](https://github.com/LoricaOS/LoricaOS/releases/tag/v1.6.2), not
the version in the development tree. Both downloaded ISO checksums matched
the published `SHA256SUMS-1.6.2.txt`. Nothing was published or re-pinned.

1. Read release-tag declarations with `python3 tools/desktop-cohort.py --json`.
   Obtained all 18 packages in a new cache using `tools/fetch-components.sh`.
   All payloads matched [the lock](../tools/components.list) (file SHA-256
   `471c7400842b30a7fbf34592ae43c0eeb6b7a01d52773d986fc6308fce238eaa`).
2. Compared all **73 regular overlay files** byte-for-byte with the live
   filesystem extracted from the public desktop ISO using `debugfs`. All
   matched. This is a component comparison, not a claim of identical ISOs.
3. Fetched coreutils 1.1.0: all 56 manifest entries were present in the
   63-binary package. The seven not selected are `base64`, `cksum`, `id`,
   `printf`, `seq`, `sha256sum`, `tar`. Don't infer a missing package from
   a deliberate base-image selection. Review adding `id` and `printf` for
   the console pass; assess size before changing the rest.
4. Keep login, services, shells, package tools and selected utilities in
   base. Keep Setup live-only. Propose a separate diagnostics profile for
   the test, benchmark and stress payloads currently in [the manifest](../rootfs.manifest);
   keep tests working before removing any. Keep extras out of default images.

**Factory inputs to revisit.** The normal scripts select musl 1.2.5 with
the OS patch recipe, BearSSL 0.6, curl 8.5.0, FFmpeg 6.1.2, Limine 12.5.2,
Bootlin's 2025.08-1 C++ toolchain and the TinySSH revision in
`tools/build-tinyssh.sh`. [Rune](../tools/build-rune.sh) currently follows
a source checkout or reuses a cached executable. Record a reviewed immutable
revision before claiming reproducibility. These are recipe observations,
not proof of what was used in previously released binaries.

### First measurement, not a performance target

Apple M3 Pro, macOS arm64, QEMU 11.0.2 x86-64 software emulation, `q35`,
`-cpu max`, 2 vCPUs, 1536 MiB, standard VGA, no network. One serial run per
image. Wall time starts before QEMU launch and ends at console `login:` or
all four desktop ready markers. After 2 seconds settling, sample the host
QEMU process over 5 seconds using `ps` CPU time and final RSS. **Not guest
RAM or guest CPU**. Different media, startup paths and image sizes confound
comparisons. Repeat before assigning a cause.

| Image | Bytes | Ready | Host RSS | Host CPU, 1 core = 100% |
| --- | ---: | ---: | ---: | ---: |
| Server 1.6.2 | 30,961,664 | 0.98 s | 151.2 MiB | 6.4% |
| Setup server preview | 82,597,888 | 7.92 s | 220.4 MiB | 5.8% |
| Desktop 1.6.2 | 45,707,264 | 1.45 s | 214.3 MiB | 11.8% |
| Pass 01 desktop preview | 86,958,080 | 6.97 s | 289.4 MiB | 12.2% |

The larger previews need a boot-time investigation. A separate pass 01 run
logged `lumen-enter` at 179 ms and `lumen-ready` at 286 ms **on the guest
clock**, not 286 ms from host launch. The Files connection check took 0.44 s
including scripted mouse delays; that's not a first-paint measurement. The
plaintext 192 MiB install test took 23.98 s total including two boots, input,
offline checks and sign-in. First visible frame, isolated copy time, repeated
samples and hardware results remain unmeasured.

## 01 · Files → Editor → Files

![QEMU frames from the locked desktop, shell-only experiment, and coordinated candidate](v2-pass01.jpg)

The greeter, compositor, dock and panel all said **ready** on the failing
images. The new [desktop test](../tools/test-desktop.py) clicks actual menus
and checks what the **applications** report. It uses a diskless offline VM;
folder and document writes go to the live RAM filesystem. In the v2 path it
also compares the tiled window contents before minimize and after restore.

| Image / change from the lock | New Folder | Editor Save | Files after closing Editor | Snap / minimize / restore |
| --- | --- | --- | --- | --- |
| Public 1.6.2 | Failed | Not reached | Not reached | Not run |
| Newly assembled locked desktop, 73/73 payload matches | Failed | Not reached | Not reached | Not run |
| Only the shell binary changed: same `v1.0.1` source, Glyph 1.2.3 | Passed | Passed | Failed | Not run |
| Candidate Lumen + shell, both apps from published packages | Passed | Passed | Passed | Passed |
| Same pair + Editor rebuilt with Glyph 1.2.3, original Files | Passed | Passed | Passed | Passed |

**Why the distinction matters.** The published shell's 1.2.2 reader consumes
4,360 bytes of menu state even when the compositor sent 2,504. Both advertise
protocol v1. Rebuilding only the shell restores initial commands but exposes
another problem: the released compositor selects the last stacked window on
close, which can be a panel instead of Files. The new focus code skips panels.
The menu adapter now translates legacy columns, sends panel snapshots keyed by
desktop-wide window ID, and retains local IDs when returning a command to an
app. The first window of two different applications can otherwise look like
the same window. A newly connected shell no longer inherits another shell's
last-sent state.

**Additional checks.** Lumen `make test` with Glyph v1.2.3 source passed
normally and with UBSan. Its socket-pair test covers both layouts, identical
menus on different windows, a fresh subscriber, invocation, clearing and
rejection of an unknown `SET_MENU` size. That is not a live shell restart
test. Setup's vendored protocol header now matches Glyph v1.2.3 byte-for-byte;
its client is still a subset, not a replacement for the full SDK.
`python3 tools/desktop-cohort.py --check-protocol` **correctly fails** on
the published shell pin. It is a conservative source comparison, not binary
inspection or runtime negotiation.

### Reproduce the original comparison

Use a clean component build directory for each repo. For the shell use
`da3baf50235c40ff58aee5467d63849e290b69dc` with `GLYPH_VERSION=1.2.3`
explicitly on `make` (the source still declares 1.2.2). For the optional
mixed-client check use Editor `v1.2.0` with the same override. Confirm each
`toolkit/VERSION` after fetching: an existing `toolkit/include/glyph.h` can
otherwise suppress the fetch. The expected Glyph 1.2.3 archive SHA-256 is
`db6488cd458f32235acc0b3deb1b556a3f5744df9b58c018752f3fdff2e81c1c`.
Use the local Lumen changes for this candidate, not the 1.3.1 package.

From LoricaOS on a configured x86-64 Linux builder, with the newly built
packages in sibling repositories:

```sh
bash tools/test-desktop-candidate.sh
mkdir -p build/review-pair
cp ../lumen/lumen.hpkg ../lumen-shell/lumen-shell.hpkg build/review-pair/
make desktop-candidate CANDIDATE_PACKAGES=build/review-pair
python3 tools/test-desktop.py build/desktop-candidate/desktop.iso --windows \
    --captures build/review-frames
python3 tools/test-installer.py build/desktop-candidate/desktop.iso --desktop
```

Use a separate input directory with `lumen-editor.hpkg` added for the mixed
case. Archive `desktop.iso`, `desktop-overlay.db`, `SHA256SUMS`, build log
and captures per run. Only use trusted development builds. Substitutions
live outside the release overlay, have explicit package identities and
hashes, and skip the distribution meta-package. Unchanged peers still
require their normal fingerprint checks. The offline fixture covers isolation,
invalid substitutions and mismatched peers. Assembly now compares written
files with their sources; a simulated missing readback stopped the build.

`make desktop-test` runs the menu test on a normal desktop build. For an
existing image, use `python3 tools/test-desktop.py PATH.iso`. The driver
requires Python 3.11+, QEMU, standard 1280×800 live defaults and the current
Glyph pointer/dock geometry. `--windows` is for the redesigned Lumen only.
These are separate from the live-boot smoke checks. Don't mark a known
failure green in CI. Remove overrides by returning to `make desktop-iso`;
the lock and published cache never use the local substitutions.

### Evidence and remaining gaps

The local test host lacked a running Linux builder. We used x86-64 ELF GCC
16.2.0 with the preview musl toolchain, built Lumen and Setup from fresh
component directories, and ran the ISO recipe with a prebuilt server root,
ESP and existing boot artifacts, without Wi-Fi firmware. This is **not** a
clean build of the entire OS. The mixed image changed four of the 73
desktop payload paths: `/bin/lumen`, `/bin/lumen-shell`, `/apps/editor/editor`
and `/usr/share/wallpaper.raw`. All 73 matched the candidate overlay.
The final preview also installed, passed offline `e2fsck` and signed in from
a disk-only UEFI boot. The shared QEMU driver was separately checked against
the earlier desktop and native 4 KiB NVMe server installer previews.

| Local or published artifact | SHA-256 |
| --- | --- |
| Desktop 1.6.2 | `01536bf20e73adba890ab9aa810f4180a7e6da21aef29a923a2cf046bc9dd33e` |
| Server 1.6.2 | `e177992261f5fff7e1e51245bf5df8f545246f6cdeedd04e30ca0d499c5506a0` |
| Earlier desktop Setup preview | `dae19b0c63ac858a31054ef929b47d2dc0a0ae9222e639001d5f22ec994eec50` |
| Earlier server Setup preview | `91c64366d6c6a5eb2b792de504cef47c2b8e9875293df64f3be7d7e6774418c8` |
| Local locked-overlay comparison | `a422641087dd90886fb9719f2ffbeabe208cfe0149b8570ac7246187d79d2529` |
| Shell-only comparison | `16275428ed33aabc2bbbd9e46c2502241a3d68f4ed95f87b39fa8430e7848272` |
| Paired candidate, both published apps | `31f25b5908ec5f88b738e8d3c445a7a5ee72005d77b686b41bd4753a3abf2b76` |
| `build/loricaos-v2-pass01-preview.iso` (mixed) | `4d20f4e84085681fddd64f738b9751391f226f6648674139cc86bb760d72d06a` |
| Mixed `desktop-overlay.db` | `86d31e3a6b61d571a10b003f7d25bcd50a2c2f9d8aa35c953a80a0c023eb33c3` |

### 01 follow-up · Source builds and panel probe

The working shell (`da3baf5` plus local edits) now requests Glyph 1.2.3
without a make override. It previously failed on `C_PANEL_CLEAR` with its
declared 1.2.2 toolkit. Both `lumen-dbg` (`6bb79a5`) and Applications
(`6d39832`) declared 1.1.1, for which there was no public Glyph artifact;
they now also select 1.2.3. Lumen and these three clients check the installed
toolkit version before linking. Tested a fresh build, a stale 1.2.2 shell
directory, a missing archive and a no-change rebuild.

The panel closes a stale dropdown when the focused app changes its menu.
The development Glyph client (`93ba04d` plus local edits) checks the hello
version and rejects incompatible event sizes instead of reading into the
next message. This is not protocol negotiation. Do not change the wire again
without agreeing on a versioned layout or feature negotiation rule.

`make desktop-probe CANDIDATE_PACKAGES=build/review` builds a second ISO
with `lumen_menu_test=1`, using the same live account as the normal desktop.
Include local `lumen`, `lumen-shell` and `lumen-dbg` packages. The test clicks
**Test → Next** in column two, then **File → Finish** after the same window
replaces its menu. The client checks both command and window IDs, closes,
and the Files → Editor → Files test follows. Both the published SDK and
the rebuilt SDK passed. The ordinary live and installed configs omit the
probe flag; the ordinary desktop test also rejects a running probe.

## 02 · Foreground jobs and terminal resize

**Two separate failures.** With the pass 01 desktop, ordinary commands in
both graphical terminals reported errors setting and restoring the foreground
group. Ctrl+C failed to stop `sleep`. Glyph opens a PTY slave
with `O_NOCTTY`; `sys_spawn` passes the descriptor into a new session, but
does not make it a controlling terminal. The interactive `stsh` now checks
for a real terminal, claims an unassigned slave with `TIOCSCTTY` and retains
a private close-on-exec descriptor across redirects. No additional
capabilities were needed. The inherited-slave regression uses `openpty`
before creating a new session; `pty.fork()` would mask this failure.

Once the shell owned the PTY, some boots lost it to **signal 28** at the
initial size update. Aegis treated unhandled `SIGWINCH` as fatal. The shell
ignores the initial resize before taking ownership for compatibility with
older kernels. That alone cannot protect other foreground programs. Aegis
now shares one default-ignore rule across signal delivery and interruptible
waits, preserving explicit handlers. Kernel changes are based on `92393b6`,
**not** the later `f15ab03` branch head inspected during this pass. That
revision reorganized default dispositions; integrate the rule there and
retest before publishing. No release pin changed.

**Evidence.** An isolated foreground test program changed its own PTY size
with `TIOCSWINSZ`, installed a handler and restored the size. The unmodified
kernel killed it on the first resize. The local build survived and delivered
the second notification. The same distinction is covered by the permanent
Aegis guest self-signal test. The process-lifecycle host test distinguishes
ignored, handled, masked and simultaneous pending signals. Both regressions
failed before the patch. `gmake dist test` passed all 43 x86-64 guest checks
and both no-init boot checks. `make -C user/bin/stsh host-test` passed 25
tests. The Aegis tty group suite and Glyph text tests passed with UBSan;
the default ASan runtime timed out on this Mac, including for a trivial test
program. Lumen desktop and menu tests and Glyph menu codec tests also passed.

For the Aegis reproduction, use `configs/full_defconfig` and run:

```sh
python3 test/process_lifecycle_test.py
HOST_SANITIZERS=undefined python3 test/tty_pgrp_authority_test.py
gmake -j6 dist test
```

The [job test](../tools/test-job-control.py) uses real keyboard input. A
second `sleep` only starts when the previous job returned 130. A third
requires status 130 from the pipeline and successful command substitution.
The test observes actual SIGINT process exits, not the echoed command. It
failed at the first interrupt on the pass 01 desktop. Three consecutive
boots of the combined desktop passed the interrupt sequence in **both**
terminals, with no SIGWINCH deaths. The same checks passed after installing
and signing in to the desktop and server. The pinned 1.6.0 kernel with the
new shell also passed a live desktop run, but still needs the kernel fix
for other foreground jobs.

The final [session checks](../tools/job_control.py) also gate jobs on the
results of `whoami | cat` and `pwd`. On the live images all three surfaces
reported `live` and `/home/live`. With `test-installer.py --jobs`, the
installed server console, Quick Terminal and Terminal all reported `river`
and `/home/river` after disk-only UEFI sign-in. This verifies the primary
account's identity and working directory, not secondary-user isolation.

### Applications preview

![Applications, captured from the live x86-64 desktop in QEMU](v2-applications.png)

Applications uses the sorted Glyph registry. Type to match a name or bundle
ID, use arrows to select, Enter to launch, Backspace to edit, Ctrl+U to
clear and Esc to dismiss. The panel contracts below the search field.
Additional pages are reachable by keyboard, wheel or buttons. The launcher
host test exercised up to 64 entries at 640×480, 800×600, 1280×800 and
2560×1600 (geometry and hit tests, **not** visual qualification at every
size). The live 1280×800 test tried an empty result, corrected it to `cal`,
opened Calendar using the keyboard and launched Files from `filem` by mouse.
Both applications reported their own connections. Search input is ASCII.

The desktop theme uses `/usr/share/icons/lorica/<id>.png` when the package
already owns `/apps/<id>/icon.png`; older clients keep their package icons.
Otherwise the OS supplies the existing fallback path. Compared all 73
package files and all 15 OS icons in the candidate filesystem, including
six separate theme overrides. There are 13 launchable apps on the live ISO;
the two icon-only directories do not add apps. A separate disk-only check
found 12 apps after installation and no matches for `instal`. Setup was
absent from both the launcher and dock.

### Combined candidate

The local images below supersede the intermediate `pass02-*-preview.iso`
experiments, which exposed the intermittent startup failure. Same host
and machine profile as pass 00. Built the kernel separately with the CI
`kconfiglib` 14.1.0 full configuration and x86-64 ELF GCC. Rebuilt `stsh`
into a copy of the previous server base. Rebuilt Glyph, Lumen, shell, probe
and Applications in isolated directories; 14 desktop peers still came from
the lock. The development archive shares the 1.2.3 version string with the
public SDK **only for this experiment**. It was not published or substituted
into the normal download cache.

Both live kernels and both 3 MiB slots on each generated ESP were checked
against the local kernel. Used `mformat` instead of Linux `mkfs.fat` and
reused the earlier recovery payload and GUI installer; no Wi-Fi firmware.
Both profiles installed on disposable disks, passed `e2fsck`, booted using
UEFI without the ISO and signed into the new account. The server used
native 4 KiB NVMe; the desktop used VirtIO. These were **plaintext** installs,
not recovery or update tests. This is not a clean production build.

| Local artifact | SHA-256 |
| --- | --- |
| Aegis stripped ELF, `92393b6` + local change | `9f32e6c91d3118a2faf047216a6fc7357b5b1d234df78a96cd24543ee3f2535b` |
| Glyph development archive | `5a94d1f142d7b23505fef088b22db4ca7760ced4aec4d892f78b10535ac01f74` |
| `stsh` | `a0375b366b1b1262ce826f0583ae2862fb7f7b455de763ac1c7b9cac89ba2705` |
| Desktop package database | `c9919ce43db7d385320b44052cd0ba3698213d642d1f7b3268e58ca642551a24` |
| `build/loricaos-v2-session-desktop.iso` | `fea54af74863266612123f71a54ff0a87634fba04e17b97b36c38ad87812307c` |
| `build/loricaos-v2-session-server.iso` | `d925ba93781671033453cecb46aa607a544acafc702680f837cc1d2ecd944dc3` |
| `build/v2/session/grid2-probe.iso` (test only) | `63fcabf8e0799c68c4a06e2cf953697c0fe9af891c3a0881a0ed2c9acc069758` |

```sh
desktop=build/loricaos-v2-session-desktop.iso
server=build/loricaos-v2-session-server.iso
python3 tools/test-job-control.py "$server" --captures build/jobs
python3 tools/test-job-control.py "$desktop" --desktop --captures build/jobs
python3 tools/test-desktop.py "$desktop" --windows --launcher
python3 tools/test-desktop.py build/v2/session/grid2-probe.iso --probe --launcher --windows
python3 tools/test-installer.py "$server" --nvme4k --jobs
python3 tools/test-installer.py "$desktop" --desktop --jobs
```

Use `--code` and `--vars` for non-default OVMF paths. The checks above
consume **existing images**; the ordinary OS recipes still fetch the
released kernel. For a new integration run, keep the development SDK in
fresh component build directories, pass their four packages to the isolated
candidate overlay, and rebuild the live image and the installed ESP with
the same reviewed kernel. Verify the active and previous kernel slots
after padding, not just the ISO's live ELF. For rollback use the
unmodified release artifacts, not the intermediate experiments. A clean
Linux build, new versioned releases, the installed multi-user job matrix,
service restart, encrypted installs and ARM64 runtime checks remain open.

## 03 · Desktop distribution

[Build, verify and repeat](desktop-distribution.md). Same host and x86-64 VM
profile as pass 00. LoricaOS `b302c30`, Aegis `92393b6`, the modified
desktop trees above, locally mirrored component sources and Chancery
`42a22cd5f8d7b0f4c0f60360705cb7f33606d904`. All results are local; no
production signing, catalog writes, version changes or release pin changes.

**Baseline.** Both batch builders omitted Shell and Video; x86 also omitted
Diagnostics. The dock packer reads `component.elf`, not the old builder's
`dock.elf`. ARM64 could package an earlier executable when an app was
missing or failed. Neither catalog build included the desktop meta-package.
The ISO seeded a DB without file lists. Herald checked the single app
executable field before consulting those lists, preventing removal of
system packages like `lumen-snake`, which have no such field.

**Batch checks.** The 18 cached packages still passed their existing
fingerprints and produced the same component DB as pass 00. Fresh builds
used the component Makefiles with a common local Glyph SDK per architecture,
ELF cross compilers, musl 1.2.5 and separately cross-built FFmpeg 6.1.2.
Both architectures produced 18 default components, four extras and a
`desktop` meta-package. Only x86-64 included `loricaos-release`. Verified
47 detached test signatures. The two catalogs had 88 matching owned
paths: 22 architecture-specific binaries and 66 identical data files.
The ARM64 overlay contained all 18 defaults plus the meta-package and no
extras. No ARM64 boot or hardware qualification in this pass.

The six package-gate tests, candidate isolation fixture, Herald parser
selftest and dependency budget passed. Removing Shell from the source mirror
and then simulating a successful build with only stale output both stopped
the batch without emitting any packages. An isolated Chancery instance
generated signed metadata for 24 x86-64 and 23 ARM64 entries.

**Installed-system check.** Built `catalog-test-media` in a separate lab
with a fresh test anchor, the 24-entry x86-64 catalog and a synthetic `0.0.0`
installed release record. Used the pass 02 server base, recovery payload and
Setup, regenerated both kernel slots on the ESP, and used `mformat` on
macOS. The desktop comparison used the same 18 catalog archives with the
new Herald and the normal public anchor. No network, no Wi-Fi firmware,
no production key. This is not a build of the entire distribution from
clean Linux inputs.

1. Installed the server onto a new 192 MiB VirtIO disk. Booted from disk
   through UEFI. `herald sync` verified the test repository via `file://`.
2. Staged `loricaos-release` and powered off at `pending-kernel`, **before**
   an ESP update. Verified the marker and changed DB offline. Rebooted,
   authenticated and ran `herald recover rollback`.
3. Installed `desktop` by name, then installed and removed `lumen-snake`.
   Checked that its executable, manifest, icon, policy, DB row and owner
   list were absent. Verified the pre-update release record and DB entry,
   and the removal of pending state.
4. Compared all 73 desktop package files, 18 owner lists and package records
   against the desktop ISO. All matched. Booted the same server disk to
   Bastion without changing its boot menu. Signed in and opened Files at
   `/home/river`. The separate desktop ISO passed launcher, menus, window
   management, plaintext installation and installed terminal job checks.

**Kernel finding.** The first interrupted-update run failed `e2fsck -fn`.
Reclaimed inodes had `i_dtime = 1`, which can be read as an orphan-list
link on an unclean filesystem. Changing just these 93 timestamps on a copy
made that check pass. Aegis now uses the deletion time, falling back to
the filesystem write time or a marker outside the inode range when the
clock is not ready. The rebuilt kernel passed 43 guest checks, two boot
checks and `python3 test/fs_security_test.py --no-sanitize` (host ASan
limitation noted above). **A fresh disk, no repairs**, passed `e2fsck -fn`
after installation, at the power-off checkpoint and after rollback and
desktop installation. This tests one recoverable interruption boundary,
not arbitrary writes or a firmware slot swap.

| Artifact | SHA-256 |
| --- | --- |
| Aegis 1.6.1 base with local signal and ext2 changes | `3cedc19aae2e551a5e23cc30f2393d1e921950ad88c209a9525d6662cbd0e513` |
| `build/loricaos-v2-pass03-desktop.iso` | `fbbf90982c917bf02eb15463861c9e1bf4fe55b488888bd5f20ebe1b500e522c` |
| `build/v2/distribution/fixture/build/catalog-test/server.iso` (test only) | `9a2e4b8aa9ac6d14574b80513037adeed1364826f4469c3427e9308f96fccf5d` |
| Candidate `desktop-overlay.db` | `15694c0245d2aa55eb9200396ec470f97372944b28b70f505aff91fe68921abc` |

**Still open.** The configured `https://herald.byexec.com` returned HTTP 530
for `Release`, its signature and both `Packages` paths from this builder.
The [GitHub snapshot](https://github.com/LoricaOS/herald-repo/tree/e5fbad24aa3543b96bc0038a8e6a2b0d847dbab2/dists/stable)
advertises only x86-64; its `desktop` 1.0.0 dependencies omit Shell and
Video. That snapshot is not evidence of the live service. Do not promote
these local same-version rebuilds. Reconcile with current Aegis, assign new
component versions, confirm release operators and repeat from published inputs.

## 04 · Installed lifecycle

**Build scope.** Local x86-64 previews, not release images. Built on macOS
arm64 with the existing x86-64 musl cross tools, the pass 03 kernel and
ESPs, and the same 18 source-built desktop packages. Reused the preview
server base and rebuilt the installers, `adminpw`, `login`, `lorica-update`
and Herald in an isolated lab. No changes to Aegis, public pins, firmware
or production signing material. This is not a clean Linux rebuild.

| Artifact | SHA-256 |
| --- | --- |
| `build/loricaos-v2-pass04-server.iso` | `6d39c9c71183bfb322d3860a4dc30a9879510ad139d755030356531e4289371e` |
| `build/loricaos-v2-pass04-desktop.iso` | `fc4a8c83245f1ab0dcc2131fa5ed3aa82bdea826684446c5a4d46db5af7eb65a` |
| `build/v2/lifecycle/same/build/catalog-test/server.iso` (test only) | `53b209f8d6cc601621fba8bfdbfcf969280eaca976d7b895f2553cc9301f7b38` |
| `build/v2/lifecycle/different/build/catalog-test/server.iso` (test only) | `be956eea5741c1ea96ba2f33b47248a5a2e66ef99cf7a96e8c56199348cc1865` |

Compared each preview's live ELF and both 3 MiB padded ESP slots to the
pass 03 kernel. Checked the live module hashes, expanded factory template
digest, installed slot hashes and recovery module hash. A recovery module
hash is **not** evidence of a working repair workflow.

**Installer and account changes.** Review shows the selected whole disk,
UEFI requirement, filesystem ceiling and unlock choice before erasure.
`adminpw --login USER` changes the login with administrator approval,
without granting a new capability, changing the admin password or rekeying
encrypted storage. The host suite exercises short writes, partial input,
duplicate and locked records, unrelated accounts and authorization failure.
The ext2 growth test used a sparse 17 GiB file and verified the 16 GiB
ceiling, preserved contents and a clean filesystem check.

**Guest checks.** The final desktop ISO passed the live desktop suite
(`tools/test-desktop.py` with `--launcher --windows`): Applications search and launch, empty results,
Files and Editor menu actions, snapping, minimizing, restoration and
focus handoff. Both plain installs also passed installed foreground job
control (`--jobs`) on the console, Quick Terminal and Terminal.

For the installation matrix, the QEMU guest had 1,536 MiB RAM, two CPUs,
no network, a 192 MiB target and a patterned 160 MiB second disk. Each
test submitted the other disk's name, canceled, verified both disk hashes,
reopened Setup, installed and checked the second disk again. Both installed
boots used UEFI with neither the live ISO nor the second disk attached.
The second session checked the saved document, new login and absence of
the live home, autologin and installer. Plain roots also got two offline
filesystem checks and a byte comparison. Encrypted roots were inspected
through the running guest, not through a host-side decryption tool.

| Setup profile | Target | Two installed boots and saved document |
| --- | --- | --- |
| Console, plain | NVMe, 4 KiB sectors | Passed |
| Console, encrypted | VirtIO, 512-byte sectors | Passed |
| Desktop, plain | VirtIO, 512-byte sectors | Passed |
| Desktop, encrypted | VirtIO, 512-byte sectors | Passed |

Both encrypted cases unlocked again with the **original** Setup password
after `adminpw --login river` changed the password accepted at sign-in.
Both desktop cases saved the document in Editor. The matrix used individual
`tools/test-installer.py --lifecycle` invocations with Homebrew's
`edk2-x86_64-code.fd` and `edk2-i386-vars.fd`; the aggregate make recipe
was checked with `gmake -n`. These are local QEMU results, not a release
sign-off. Neither the Linux-only chroot suite nor the full CI build ran here.

**Update findings.**

- The cached pass 03 release package contained a different ELF despite
  matching version metadata. Limine pins the padded slot hashes and the
  EFI loaders enroll the configuration. The old slot writer would have
  invalidated the primary boot entry. The updater now compares the slot
  read-only, refusing a different kernel and retaining the pending
  transaction. A new boot-chain delivery design is needed before replacing
  kernels in place.
- Checking immediately after `herald recover rollback`, before another
  package operation, exposed four disconnected staging directories in
  both fixtures. Herald flushed restored data **before** deleting the
  transaction tree. It now flushes the cleanup too. Both fresh-disk
  rollback checkpoints passed `e2fsck -fn` without repairs.
- During a full update, a second administrative operation could get a
  transient `EAGAIN` before the prompt and report a missing administrator
  record. Login now distinguishes a temporary refusal from other failures
  and waits once. Every child still authenticates independently.

**Signed update results.** Two offline Chancery fixtures, each with a fresh
test anchor and a separate plaintext VirtIO disk, started with synthetic
`0.0.0` release metadata. Each saved `untitled.txt`, staged the signed
release, powered off at `pending-kernel`, booted again and rolled back.
The release file, version, package record and staged ELF matched the
pre-update snapshot. No extra guest `sync` or repair was used between
rollback success and shutdown.

| Full `lorica-update` retry | Result | Clean `e2fsck -fn` checkpoints |
| --- | --- | --- |
| Pass 03 kernel (`3cedc19a…`) | Signed `1.7.0` package finalized; pending state removed. | 6/6 |
| Different kernel (`d9b8e240…`) | Explicit refusal; booted with rollback data intact, then reverted the package. | 7/7 |

Both disks retained the exact 8 MiB ESP and document bytes at every
post-staging checkpoint. On each disk Herald installed `desktop`, installed
and removed Snake, and matched all 73 default desktop files, ownership lists
and package records against the preview ISO. After graphical sign-in, Files
opened at `/home/river` and Editor reopened and saved the existing two-line
buffer. The final offline comparison matched the original file byte for byte.
These tests exercise package recovery on a bootable system, not arbitrary
power cuts, encrypted updates, physical hardware or standalone recovery.

See [the four installation scenarios](installation.md#repeatable-tests)
and [the two staging scenarios](desktop-distribution.md#isolated-end-to-end-test).

## 05 · Glyph client controls

![QEMU: original Calculator, new Basic in dark, new Scientific in light](v2-calculator.png)

**Scope.** Real Lumen clients, not a mockup. Glyph now shares logical
geometry, rounded controls, hit testing, enabled-only keyboard order,
masked fields, validation, switches, progress, line symbols and clipped
type. Setup uses them throughout the wizard; disk writes and authorization
remain in libinstall. The dock recognizes Setup's window title. Calculator
adds the pending expression and six in-memory history entries. `H` toggles
history, `M` cycles modes, Tab or arrows move focus and Enter activates.
Escape leaves history before closing. The display shrinks and then shows
the rightmost digits with a visible ellipsis.

![Setup: the confirmation error in dark and encryption settings in light](v2-setup.jpg)

**Coverage.** The UI and monospace fonts were loaded from the image. The TTF
path measures and draws the same UTF-8 scalars. It handles precomposed Latin,
Greek and math symbols where present in the chosen face. Missing glyphs
and invalid bytes get visible fallback characters. No complex-script
shaping, bidi, IME, grapheme-aware editing or color emoji. The bitmap
fallback is primarily ASCII. Setup still accepts printable ASCII passwords
and restricted account names. The keyboard protocol is not a Unicode input
method. Themes are read on client startup; no claim of live-wide retheming.

The opt-in create-window flag uses existing request and reply sizes. Lumen
keeps unmodified clients at their original size. It uses screen height,
not reported physical DPI, and respects space for the title, panel and dock.
The two new clients rasterize directly at the assigned pixel size; the shell,
title bar, dock and other applications are **not** scaled by this change.

| Guest framebuffer | Calculator client | Setup client | Dark | Light, animations off |
| --- | --- | --- | --- | --- |
| 800×600 | 400×438, compact rows | 760×436 | Passed | Passed |
| 1280×800 | 400×540 | 760×436 | Passed | Passed |
| 1920×1080 | 600×810 | 1140×654 | Passed | Passed |

`tools/test-design.py` captured 19 screens per case (114 total) on disposable
QEMU guests. It compared the result region of `128 × 24` with direct entry
of `3072`, exercised empty/populated history, division by zero, clear,
long input, keyboard mode switching, username overflow and password
mismatch, corrected the account, checked the disabled and armed erase
states and canceled without changing the disk. The two 1280×800 previews
also passed `tools/test-installer.py --desktop --lifecycle`: plaintext
installation, non-target preservation, two disk-only UEFI boots, login
change and saved document. The dark ISO passed launcher, menu, snapping,
minimize, restore and focus tests. Encrypted installs were **not** repeated
on these bytes.

**Performance.** Same host and QEMU configuration as pass 00. One sample
each; the idle samples are host process measurements, not guest resources.

| Image | Ready | Host RSS | Host CPU, 1 core = 100% |
| --- | ---: | ---: | ---: |
| Pass 01 preview recorded in pass 00 | 6.97 s | 289.4 MiB | 12.2% |
| Pass 04 remeasured | 6.32 s | 291.8 MiB | 10.2% |
| Pass 05 dark | 6.13 s | 285.7 MiB | 9.4% |

Pass 00 did not measure client frame cost. Compared the earlier Calculator
and Glyph sources directly with the candidate using the same UI font,
400×540 dark canvas, native macOS arm64 `cc -O2`, median of five batches
of 1,000 warm paints. Full repaint rose from **40.5 to 92.3 µs**. Entering
another digit fell from **39.9 to 5.1 µs** by repainting only the display
when no other control changed. The host test compares incremental frames
byte-for-byte against full frames. Presentation is stubbed: the real client
still copies its whole buffer and these figures exclude IPC and compositing.

**Artifact boundary.** This used the pass 04 server base, ESP and unchanged
local Aegis ELF, without Wi-Fi firmware. Rebuilt Glyph, Lumen, Dock,
Calculator and Setup. The other 15 packages were the pass 03 local builds.
The three rebuilt packages linked the same `libglyph.a`; the vendored
renderer and controls in Setup match the external sources. Checked the
module hashes, expanded install template, packaged executables, owner paths
and package records for both preview ISOs. Not a clean Linux release build.

| Artifact | SHA-256 |
| --- | --- |
| `build/loricaos-v2-pass05-desktop.iso` | `f14ff1351a0d06c13858da8665a9ca285fc19a30f9321fd832eef8686ff3db87` |
| `build/loricaos-v2-pass05-light.iso` | `bf771b98ea1aef716fdd79ae2caa939e2437b8f2300a2ffc8ed5dd3d093a0ee3` |
| Development `libglyph.a` | `95c44fc6be87439eb690327b740e6f8f7b9b87b730353af4064014aa1b259b1a` |
| Local Calculator archive | `174e62b6444ef3989be40df32343e69f665f949ab0d67a2c54a5d20cd2ade07f` |

**Reproduction.** The Calculator repository was not attached. The
[handoff patch](lumen-calculator-pass05.patch) contains the client, its
host tests and documentation, against the `1.2.0` snapshot whose `src/main.c`
SHA-256 is `3aa3b1e9c625132884399b4ebe63418c4bd302f0121c80d891b91dc1f3647093`.
Use `git apply --check` and then `git apply` from a fresh Calculator
checkout. A clean replay of the patch produced the exact preview ELF.
Do not publish under the existing version numbers. Build the coordinated
component set with the development Glyph sources as in the
[distribution procedure](desktop-distribution.md), placing only the 18
default archives in `build/review-default`. Use the same reviewed local
kernel inputs for both the OS and packages. Do not overlay an SDK on an
existing `toolkit/` directory.

```sh
make design-test-media CANDIDATE_PACKAGES=build/review-default
for size in 800x600 1280x800 1920x1080; do
    python3 tools/test-design.py "build/design-test/dark-$size.iso" \
        --size "$size" --captures "build/frames/dark-$size"
    python3 tools/test-design.py "build/design-test/light-$size.iso" \
        --size "$size" --light --captures "build/frames/light-$size"
done
```

Default live media and the installed ESP do not receive a resolution
override. The 1280×800 case assumes QEMU's standard VGA default. The
other four request a mode in the test ISO's Limine configuration. Host
checks included the then-current UI font, all eight accent presets, clipping
and pitch guards, pointer cancellation and 2× layout. Glyph, Lumen and
Calculator host checks used UBSan; the combined ASan run stalled on this
host and was stopped. CI retains its default sanitizers.

## 06 · Bastion and the desktop

**Local preview, x86-64 QEMU.** These images deliberately boot to a
greeter instead of auto-starting the desktop. Use `live` in both fields
on the preview ISO only. The installed machine uses the account created
in Setup. Neither release pins nor kernel source changed.

![Installed Bastion greeter, dark](v2-bastion-dark-greeter.jpg)

![Installed Bastion lock, light](v2-bastion-light-lock.jpg)

![Live desktop after sign-in](v2-desktop.jpg)

### What changed

- Bastion and Lumen share Glyph's centered, bilinear wallpaper crop.
  The prompt uses system artwork, not a capture of an open session. It
  caches the form backdrop, refreshes the clock by minute and releases
  screen storage at handoff. The card scales to 150% at 1080p and 200%
  at 1440p. Login supports printable ASCII, Tab, Enter, Backspace, Escape
  and primary pointer input. The lock form fixes the account and clears
  the password on failure. Input diagnostics remain opt-in.
- The previous guest logged a lock request but stayed on the desktop.
  A signal-based prototype showed the form but failed to resume reliably.
  The paired Bastion and Lumen builds use inherited one-way pipes. Lumen
  stops consuming input and presenting until Bastion authenticates the
  locked user. No credentials cross that channel. The local Glyph libauth
  sources match LoricaOS's checked identity API. No capability grants
  were added. Do not distribute either side of the handoff independently.
- `Ctrl+Alt+L` locks. `Ctrl+Alt+Q` requests sign-out, with Cancel selected
  by default. Save documents first: sign-out disconnects clients, not a
  per-app unsaved-work negotiation. Setup must be closed. Autologin is a
  startup choice, not an instruction to undo an explicit sign-out.
- The shell owns the system and app menus, clock, quick controls and
  notification inbox. The welcome notice opens the guide; the system
  menu can reopen it. Wi-Fi notices link to Network Manager. The dock
  activates the first known window for a pinned title, indicates focus,
  running and minimized states, and keeps additional windows separate.
  Title matching is a heuristic. Both clients reconnect after logout.
- Overview (`Alt+Space`), Applications and Run (`Ctrl+Alt+R`) match
  substrings of display names and bundle IDs in Glyph registry order.
  Overview puts windows first. Run previews the first matching app;
  it is not a command interpreter. Window titles and their focus markers,
  pointer hit-testing, snap, activation and sign-out remain Lumen's job.

### Qualification and boundaries

Both 1280×800 images passed the live session checks: rejected sign-in,
mouse submit, separate `vigictl restart` of both panels, action on the
welcome notification, launches from Overview, grid, dock and Run, actual
File menu commands in Files and Editor, snap/minimize/restore, two tiles
with focus transfer, wrong-password retry on lock, resume, cancellation
and confirmation of sign-out, and a second login and Calculator launch.
The tiled client regions (rows 70–679) were byte-identical after unlock.
Closing Calendar explicitly matters: Escape doesn't end that app and a
running, unpinned task changes the dock's center.

The two plaintext desktop installations used throwaway disks and OVMF.
Each passed cancellation without disk changes, non-target preservation,
disk-only UEFI startup, lock/unlock on both boots, document recovery after
a login password change, offline filesystem checks and absence of the
live installer, live home, autologin file and installer dock item. The
light image has `animations=off`. These are system theme fixtures, not
per-account sign-in customization.

All six dark/light combinations at 800×600, 1280×800 and 1920×1080
passed `test-design.py --session`: keyboard sign-in after a rejected
attempt, Calculator arithmetic, a pixel-identical Calculator client on
resume, history and input checks, Setup validation, cancellation with
an untouched target, and confirmed sign-out. Host checks included Bastion (including
font/artwork fallback, overflow, cancellation, masking and pitch guards),
Glyph, Lumen, Applications, OS auth migration, package verification,
boot configuration and the separate diagnostic menu probe. Used UBSan for
Bastion, Glyph rendering and Lumen; not an ASan qualification.

Native `make test GLYPH_SRC=../glyph` with the UI font from that pass
in Lumen (`-O2`, Apple arm64): three 100-frame runs took 0.781–0.798 ms
per opening frame and 0.601–0.623 ms per drag frame. 100,000 idle calls
produced no paints. One synthetic opaque 640×480 client, 1280×800 target,
real title/shadow/damage code, no guest IPC, GPU or refresh-rate claim.

One host QEMU sample per image (Pass 00 procedure, with manual live login
including scripted typing). No improvement claim; in particular, the
motion-on idle sample was higher and needs repeated isolated measurement.

| Image | Greeter | Panels ready | Host RSS | Host idle CPU |
| --- | ---: | ---: | ---: | ---: |
| Previous stack, autologin removed | 6.22 s | 7.50 s | 286.3 MiB | 8.8% |
| Dark | 6.54 s | 7.88 s | 280.4 MiB | 13.5% |
| Light, motion off | 6.84 s | 8.04 s | 280.4 MiB | 5.8% |

This is **not** validation of multi-user isolation, cleanup of detached
jobs, loss of the display manager, suspend/resume, encrypted updates,
real wireless/audio/battery hardware or a clean release build. The
inbox is shell-local, not a general application notification service.
The dock, panel and title bars still use fixed physical sizes. Full
desktop scaling, protocol-level app identity and multi-account testing
remain open.

### Artifacts and reproduction

Reused the previous server base, ESP, Setup, 12 default packages including
Calculator, and unmodified local Aegis ELF without Wi-Fi firmware. Built
the development SDK and fresh Bastion, Lumen, shell, dock, Applications
and Run archives. The loader verified 18 packages and 73 owned files.
These are unsigned development archives, not new releases or version pins.

| Artifact | SHA-256 |
| --- | --- |
| `build/loricaos-v2-pass06-desktop.iso` | `33952afbba68bf10682e9470a986bad8b100b7ee7d97951753379a4cf5db0659` |
| `build/loricaos-v2-pass06-light.iso` | `88782b663e649998ceb20a1b1037d1e2664e7de15e8eb9d4178c71e1a0474c31` |
| Aegis ELF | `3cedc19aae2e551a5e23cc30f2393d1e921950ad88c209a9525d6662cbd0e513` |
| Development `libglyph.a` | `fb08704712fdae281fecce8b7448f034cc3f39e6dfe3af9f095b9d074186eb8d` |
| Development `libauth.a` | `cec4b22201d285cb0314386ba0c97e5b8aa4bfaa876b468fe7d60ba1d2bc1920` |

Run was not attached. The [Run patch](lumen-run-pass06.patch) applies
to the 1.2.0 snapshot, `src/main.c` SHA-256
`4526c22bd1f7406ab2d0c49604839115ac3eee0f25298097f9c24f19348deb58`.
The preview built from a clean replay of that patch. Use `git apply --check`
and `git apply` in a fresh Run checkout; also use the Pass 05 Calculator
patch. Build with the [development component procedure](desktop-distribution.md).
The media recipe ran in the isolated preview lab with its base, ESP, kernel,
Setup, Limine and release database supplied, not rebuilt. The checksummed
ISOs above were assembled separately from the same packages.

```sh
make session-test-media CANDIDATE_PACKAGES=build/review-default
for theme in dark light; do
    iso=build/session-test/$theme-1280x800.iso
    python3 tools/test-desktop.py "$iso" --session --windows --launcher \
        --captures "build/frames/$theme-session"
    python3 tools/test-installer.py "$iso" --desktop --session --lifecycle \
        --captures "build/frames/$theme-installed"
    opt=
    if [ "$theme" = light ]; then opt=--light; fi
    for size in 800x600 1280x800 1920x1080; do
        python3 tools/test-design.py "build/session-test/$theme-$size.iso" \
            --session --size "$size" $opt --captures "build/frames/$theme-$size"
    done
done
```

Use `--code` and `--vars` on hosts with non-default firmware paths.
The normal `desktop-candidate` remains an autologin image; do not give
its test driver `--session`.

### 06 follow-up · LoricaOS and AEGIS lettering

![Original and refined AEGIS at boot and panic sizes](v2-aegis.png)

AEGIS was the original name of the combined OS and kernel. Its open A,
split E and uppercase silhouette predate the repository split. The revised
drawing gives the A and E room at the baseline, uses the slope of the A
for the E and G cuts, and smooths the curves of the G and S. Aegis owns
`assets/aegis.svg` and both generated coverage masks. The sizes, placement,
colors, tagline and framebuffer code are unchanged.

![Original and new LoricaOS wordmarks and badges](v2-loricaos.png)

Lumen's `assets/logo.svg` is the master for the LoricaOS emblem and
outlined lettering. Its folded L recalls the shield, and the ridge and
sun come from the V2 wallpaper. Bastion and Setup use the reverse
wordmark from `/usr/share/logo.raw`. The shell, Welcome, About and dock
use `/usr/share/icons/lorica/LoricaOS.png`, now included in `lumen.hpkg`
so it also travels with a packaged desktop installation. Keep the
[older image fallback](../rootfs-desktop/apps/LoricaOS/icon.png) identical
to Lumen's `assets/LoricaOS.png`. Other icons, fonts and wallpaper stayed
byte-for-byte the same. The captures in the preceding section document
the earlier Pass 06 images.

![Installed LoricaOS greeter in QEMU](v2-identity.jpg)

**Local verification.** Both artwork repositories provide
`python3 tools/render-logo.py --check` (resvg-py 0.2.6 and Pillow 12.2.0).
Normal builds use the exported files. Aegis `gmake test` passed, including
both no-init smoke boots. Replacing only the two old mask byte sequences
in the Pass 06 stripped ELF reproduced the new 595,648-byte ELF exactly.
The actual 218×56 boot mark and the 200×51 mark in the deliberate no-init
panic matched the masks after the kernel's scaling and blending.

Rebuilt the development SDK, Lumen, Bastion, shell, dock, Setup, and the
preview ESP with both kernel slots. The new loader run verified 18 packages
and 74 owned files. Booted dark and light x86-64 previews at 800×600,
1280×800 and 1920×1080. Compared the sign-in, lock and Setup captures to
Pass 06 outside the branding, clock, pointer and top-bar areas. Checked the
shell menu, notification, Welcome and About at 1280×800. The light preview
passed `test-desktop.py --session --windows --launcher`; the dark preview
passed `test-installer.py --desktop --session --lifecycle` with a plaintext
UEFI installation and two disk-only logins. No release pins changed.

| Local artifact | SHA-256 |
| --- | --- |
| `build/loricaos-v2-identity-desktop.iso` | `1a6fc1b7557256c4fdd36d02191af58c682feded206ee440f54969c29697e838` |
| `build/loricaos-v2-identity-light.iso` | `73cd3e7bdd1eeb83f7359e8dc68c8c395d93d51ec1e9259688176ca43e4b69f2` |
| Aegis ELF | `fe3316edc85e63a1f4bebc803fac2f0b2e86154556c59f8e75a42151cfd16ed6` |

## 07 · Documents

![Files and Editor tiled with a document reopened from a folder with spaces](v2-documents.jpg)

**Try it.** Sign in to the live preview with `live` in both fields.
In Files, `Ctrl+N` creates a folder, Enter opens it, and `Ctrl+E` creates
a document in it and starts Editor. Save with `Ctrl+S`, then Escape to
close. Copy and paste in the same directory to choose a new name.
`Ctrl+U` clears a dialog field; `Ctrl+R` renames the selection. `Ctrl+T`
starts Terminal **in the displayed directory**, without changing `HOME`.

Files and Editor share Glyph's Open dialog (`Ctrl+O`); Editor also has
Save As (`Ctrl+G`). Files uses extension defaults and the per-user
`.openwith` mapping for Editor, Images and Tunes. Lumen holds one
session clipboard for text (up to 1,023 bytes) or file paths (255 bytes).
Only the focused client can publish or request it. Terminal's menu
preserves Ctrl+C for job control. Pasting a file quotes its path, without
submitting a command. Dragging from Files to Editor opens rather than
moves the file.

**Preventing lost edits.** Editor no longer truncates lines at 511 bytes,
expands tabs on load, or strips CRs. It refuses invalid text or more than
512 KiB instead of presenting a partial editable buffer. Normal saves
check the loaded bytes against disk. Existing files are staged beside the
destination, synced and closed before rename; new files use exclusive
creation. Failed saves keep the modified state. Close, New and Open
offer Cancel, Discard or Save. On a sign-out request Lumen brings a
modified window forward for review. Resolve it, then request sign-out
again. This is cooperative, not crash recovery or protection against
simultaneous writers. The in-tree installer only needs the shared
rendering changes; the document APIs live in the external Glyph SDK.

**What ran.** The dark and light 1280×800 x86-64 live guests created
`journal/notes.txt`, copied it, renamed the copy and revised it. Both
cancelled a Save As overwrite and a conflicting paste, exercised unsaved
sign-out, checked the shell's actual directory, signed out, signed back
in, reopened the original via the chooser, dropped it onto another Editor
window, pasted the selected text into a new document and ran `diff`.
In a separate guest, Terminal accepted a path containing spaces via its
Paste menu. The light image also passed the Pass 06 session, panel,
launcher and window checks. At 800×600 and 1920×1080 in both themes,
checked creation, save, Save As, conflicting paste and Terminal launch.

Installed the dark preview on a disposable plaintext UEFI disk, including
cancel and non-target disk checks. Locked and resumed, changed the account
password, booted again without the ISO and reopened the file. Offline
inspection found exactly `morning\ncoffee\n` in `notes.txt`, `revised\n`
in both `review.txt` and `archive/review.txt`, and no `draft.txt`.
Glyph's host test injected short writes followed by ENOSPC into both
save and copy, compared bytes and checked cleanup. This did **not** fill
a guest filesystem. The host editor test covered UTF-8, CRLF, a 4 KiB
document with a long line, external edits, invalid input and unsaved
choices. No encrypted install or ARM64 run in this pass.

**Separate output issue.** A 413-byte journal reopened intact in Editor
but `cat` printed only a prefix to Terminal. Reproduced with a 411-byte
single line: `wc -c notes.txt` and `cat notes.txt | wc -c` both reported
411, `tail -c 11 notes.txt` showed the final marker, and Editor reopened
411 bytes. Direct `cat notes.txt` did not display the marker. The pinned
[coreutils 1.1.0
cat](https://github.com/LoricaOS/coreutils/blob/v1.1.0/src/cat/main.c)
does not retry short writes. Do not use terminal text alone as a file
integrity check. Follow up in coreutils; neither it nor Aegis was changed.

### Dock edges

![Before and after, actual-size docks and 4× nearest-neighbor detail](v2-dock-icons.png)

The [800×600 light capture](v2-files-light.png) made the black fringes
particularly visible. The 14 app tiles now have RGBA edges instead of
black-matted outlines. Glyph filters the covered area of each source
pixel into a cached ARGB sprite, then blends with the real background
on every draw. RGB-only icons (including the existing LoricaOS badge)
still use a black key before filtering. The dock, Applications, Run,
shell, Welcome and Setup use the shared renderer. The light and dark
idle docks matched independent calculations for every pixel in all
seven 48×48 boxes, including 672 partially covered pixels per theme.
Leaving the hover target restored the exact idle tray. The old light
capture fails the new pixel check.

### Reproduction and release boundary

The three app repositories were not attached. These are handoff patches,
not changes to their published packages:

| Patch | Source commit |
| --- | --- |
| [Files](lumen-filemanager-pass07.patch) | `28e2ab86442e35928e88d89c924038987c69155c` |
| [Editor](lumen-editor-pass07.patch) | `1a2c7512d78b663bfff8a269bae8d490ce387149` |
| [Terminal](lumen-terminal-pass07.patch) | `589a0e4ce9db3c4cb49d07465140502ad0da2a03` |

The **released** Files 1.2.0 payload matched `tools/components.list` and
contains the unsupported-folder-copy message. Its [tagged source](https://github.com/LoricaOS/lumen-filemanager/blob/762dfacbfddcf7f75d500d7d1047ab7fcc77e176/src/main.c)
uses `rmdir` for folders. The patch targets the later recursive branch.
Its tree tests passed on the host. Do not promise recursive operations
in 1.2.0, or transactional behavior for whole trees on this branch.

In a clean copy of each listed revision, use `git apply --check` and
`git apply` with the corresponding patch. All three clean replays
matched the tested sources. In Files and Editor run `make check
GLYPH_SRC=/path/to/glyph`. Build against a fresh development Glyph SDK
and the matching Lumen, following the [distribution procedure](desktop-distribution.md).
Keep the Pass 05 Calculator and Pass 06 Run patches. These local builds
reuse the branded base, ESP and byte-identical Aegis ELF. All 18 archives
and 74 owned files passed staging. Checked all 40 files in the nine
rebuilt packages and all 15 theme icons against both 1280×800 images.
No release version, capability or package pin changed in this pass.

```sh
for theme in desktop light; do
    iso="build/loricaos-v2-pass07-$theme.iso"
    python3 tools/test-desktop.py "$iso" --session --documents --captures "build/docs-$theme"
    python3 tools/test-dock-icons.py "build/docs-$theme/desktop.ppm"  # Pillow
done
python3 tools/test-desktop.py build/loricaos-v2-pass07-light.iso --session --launcher --windows
python3 tools/test-installer.py build/loricaos-v2-pass07-desktop.iso --desktop --session --lifecycle --documents
```

For non-default UEFI firmware paths, pass `--code` and `--vars`.

| Local artifact | SHA-256 |
| --- | --- |
| `build/loricaos-v2-pass07-desktop.iso` | `aaac69b27b450bffa72fe4c9ac543c55d831db1c1a27c2749f2665e5d8cf8e38` |
| `build/loricaos-v2-pass07-light.iso` | `d3029d3379fe68a1cf28ce84523347e570f52b2fcfd8713fb103cc135068c211` |
| Development `libglyph.a` | `3d679165da0db108e83b06a13350b7c53c45d168a94817676f456d58a0d07244` |

## 07.5 · Materials

[Dark workspace](v2-glass-dark.jpg) · [Light workspace](v2-glass-light.jpg)

The local default is the **Full glass** Files study, not the clearer variant.
Lumen samples one radius-10 backdrop before the window shadow. Glyph weights
each layer separately, including antialiased text and PNG edges. Body
transmission is 58/256 dark and 51/256 light; the title adds 12/256, the
rail uses 76/256 and 67/256 respectively. Cards and selections transmit
less. This is not a whole-window fade. Documents, pictures, decoded video,
game boards, modal file dialogs and red administrator headers keep solid
pixels. Fixed Terminal color schemes keep their own background.

All 13 live apps use glass, including Setup. So do Welcome/About, Quick
Terminal, Error Viewer, Applications, Overview, the dock, bar, notifications
and menus. The greeter and lock screen still render independently. The
four optional apps were built and tested in a separate image, not added
to the default inventory. The solid blue diagnostic probe is still a
legacy client. Unflagged windows get glass titles without reinterpreting
arbitrary client pixels. The study's temporary Ctrl+G switch is not part
of this build.

### Source and release boundary

Use the development Glyph, Lumen, shell, dock and Applications worktrees,
and the matching in-tree Setup and Glyph subset. Start with the same
component sources as the distribution preview, **including** the Pass 05
Calculator, Pass 06 Run and Pass 07 Files, Editor and Terminal patches.
The [16-client handoff](v2-glass-clients.patch) is relative to the parent
of the component directories. Apply it in a disposable source mirror, not
in the OS checkout. To select one app, add `--include='lumen-settings/*'`
to both `git apply` commands below, substituting its directory name.

```sh
# From LoricaOS, with an absolute COMPONENT_ROOT outside any Git checkout:
patch="$PWD/docs/v2-glass-clients.patch"
(cd "$COMPONENT_ROOT" && git apply --check "$patch" && git apply "$patch")
bash tools/build-desktop-packages.sh x86_64 image
```

All 16 `src/main.c` files replayed byte-for-byte. The image build verified
19 archives including the desktop meta-package. Candidate staging used
the 18 components (74 owned files); the separate optional-app fixture
verified 22 components (89 owned files). Rebuilt live Setup against its
vendored Glyph. Reused the Pass 07 base and byte-identical Aegis ELF. No
release pins, capabilities or published artifacts changed. The v1 request
sizes are unchanged, but old compositors cannot resolve the new pixel
format. Ship Lumen before the clients or update the cohort together.

### Checks

In both themes, `--glass` compared samples from every standard application
title and client area except Setup to an independent integer blur and
compositing reference, with separate checks for the Files rail and opaque
Editor paper. The Setup and Calculator tests used the same reference at
800×600, 1280×800 and 1920×1080. A separate guest run checked title and body
pixels on 2048, Snake, Minesweeper and Feeds. Feeds does a synchronous
initial refresh; the offline close check needed a longer timeout.

On separate media fixtures with the same compositor and application
binaries, Images displayed a 640×400 PNG at 100% containing all three
legacy key colors. Every RGB pixel matched the source in both themes.
An MPEG-4 color-bar clip also produced identical 960×544 playback areas
including black side bars across the two themes. These test files are
not on the normal previews.

Both themes passed the shell, launcher, window, lock/resume and document
workflows. All seven dock tiles matched at every pixel, including 672
partially covered pixels per theme. Closing Terminal over the journal
restored an identical 1280×800 capture in each theme. The dark preview
also passed the two-disk Setup lifecycle and exact document checks after
a second disk-only UEFI boot.

```sh
for mode in dark light; do
    iso="build/loricaos-v2-glass-$mode.iso"
    python3 tools/test-desktop.py "$iso" --session --glass "$mode" --captures "build/glass-$mode"
    python3 tools/test-dock-icons.py --wallpaper "$COMPONENT_ROOT/lumen/assets/wallpaper.raw" \
        "build/glass-$mode/desktop.ppm"  # Pillow; native-size wallpaper
    python3 tools/test-desktop.py "$iso" --session --launcher --windows
    python3 tools/test-desktop.py "$iso" --session --documents
    light=; if [ "$mode" = light ]; then light=--light; fi
    python3 tools/test-design.py "$iso" --session --glass $light --captures "build/design-$mode"
done
python3 tools/test-installer.py build/loricaos-v2-glass-dark.iso --desktop --session --lifecycle --documents
```

The motion-off light fixture and motion-on dark fixture used the same
components. Use `--size` with matching media for other resolutions and
`--code`/`--vars` for non-default OVMF locations. Host tests covered
legacy keys and title-strip growth, cache reuse through Overview, backdrop
invalidation, admin headers, channel saturation, antialiasing and pitch.

Native Apple M3 Pro, optimized software compositor, two overlapping
640×480 clients on the 1280×800 wallpaper: median of five 35-frame runs.
Foreground changes cost 1.39 ms solid vs 1.76 ms glass; lower-window
changes 1.38 vs 2.70 ms. The full backdrop cache was 1.25 MiB **per window**
at that size. No paints in 10,000 idle calls. These are not guest FPS
or hardware qualification numbers.

| Local preview | SHA-256 |
| --- | --- |
| `build/loricaos-v2-glass-dark.iso` | `3a6a1733756786d8000c2eb64922c1e2235285447251147618be65b7a09bfa61` |
| `build/loricaos-v2-glass-light.iso` | `3a5b951a6552ee039a0c3f7695caecfff8195e4e504465d8c4637715efc9a192` |

## 08 · Settings

[Dark](v2-settings-dark.png) · [Light](v2-settings-light.png) ·
[Settings handoff](lumen-settings-pass08.patch) ·
[15 companion clients](v2-settings-clients.patch)

Settings opens on Appearance. The sidebar groups 12 pages into Personal,
Devices & services and This computer. Press `Ctrl+F` or `/` to search. Try
`glass`, `cursor` or `volume`: Enter focuses the matching control without
changing it. Use arrows or Tab to move, Enter or Space to apply, and Escape
to cancel. Window content is 864×600 at 1280×800, 798×438 at 800×600
and 1296×900 at 1920×1080. Each screenshot above is an unscaled crop of
the corresponding 1280×800 guest.

### What the controls change

- **Appearance:** Light or Dark, eight accents, Solid / Frosted / Clearer,
  four wallpaper presets and a PNG, JPEG or BMP chooser. The file stays in
  place. The compositor falls back to the shipped wallpaper if it cannot
  load the selected picture. Reset restores Dark, Indigo, Frosted and the
  LoricaOS wallpaper without changing other pages.
- **Desktop & Dock, Pointer, Terminal:** night light, animation and hover
  lift, pointer speed, scroll direction, double-click timing shared by Files
  and resizable title bars, and a test target. Terminal previews the six
  actual Glyph schemes, size and cursor. History depth and blink are separate.
- **Sound & Alerts, Date & Time:** Quick Controls and Settings share a
  per-user media level. Tunes and Video apply software gain to decoded
  stereo frames, not the hardware mixer. Wi-Fi banners and the unread dot
  are independent of the inbox. The clock supports date, seconds, 12/24-hour
  format and a fixed UTC offset in 15-minute steps, not daylight-saving rules.
- **Network, Storage, App Access, System:** read interface configuration,
  mounts, reported drive health, declared app policies and machine details
  on entry or refresh. A configured address does not prove internet access.
  App Access does not modify or report live grants. Network Manager and
  System Monitor remain separate apps.
- **Account, Power and system changes:** the hostname lasts until reboot.
  Time sync and [automatic login](autologin.md) are system policy. Settings
  checks the return value and reads back the result, not a local toggle.
  The current setter only enables automatic login for `root`; the app does
  not offer that action when the account is absent. Session and power actions
  go through Lumen for unsaved-document review. Restart and shutdown default
  to Cancel.

### Live changes and persistence

Glyph reads `/etc/aegis/theme.conf`, then `$HOME/.config/aegis/theme.conf`.
It writes a temporary file beside the destination, syncs, closes and renames
it. A failed save restores the in-memory value. The reader retries short
reads up to EOF, including those ending at a memory-page boundary. A single
read previously left the end of the file (including media volume) invisible
to some processes. Whole-file replacement does not serialize simultaneous
writers.

Lumen checks for changes once per second. Glass-capable apps get `EV_THEME`
and reload their own preferences. The independently launched shell and dock
receive `EV_PANEL_THEME` on connection and change, without the user's home
or wallpaper path. The shell requests a level change on slider release.
The compositor merges it with the current preferences and publishes it for
the session. The in-tree Setup client also handles the reload event.

### Reproduce the local preview

The Settings and 15 other app repositories were not attached. Use disposable
mirrors with the [07.5 changes](#075--materials) already applied, including
the optional sources for the full client patch. Use the matching development
Glyph, Lumen, shell, dock, Applications and in-tree Setup. The Settings patch
is relative to its **own** directory; the client patch is relative to the
**parent** of the app trees. Use a new `OUT` and the toolchain described in
[desktop distribution](desktop-distribution.md).

```sh
# From LoricaOS; COMPONENT_ROOT is an absolute path outside a Git checkout.
settings="$PWD/docs/lumen-settings-pass08.patch"
clients="$PWD/docs/v2-settings-clients.patch"
(cd "$COMPONENT_ROOT/lumen-settings" && git apply --check "$settings" && git apply "$settings")
(cd "$COMPONENT_ROOT" && git apply --check "$clients" && git apply "$clients")
OUT="$PWD/build/review-settings" bash tools/build-desktop-packages.sh x86_64 image
```

Replayed Materials plus both patches from the pre-glass mirrors and compared
all 16 apps' C sources and headers. Rebuilding Settings from the replay with
the preview SDK produced the same stripped ELF as the candidate overlay.
The image build verified 19 packages including the meta-package; the desktop
overlay verified 18 packages and 74 owned files. Also rebuilt the four optional
apps separately. The kernel ELF matched the Materials build byte for byte.
No release pins or app policies changed for this pass. These are local
unsigned candidates, not the result of fetching published components.

### Checks

```sh
for mode in dark light; do
    iso="build/loricaos-v2-settings-$mode.iso"
    light=; if [ "$mode" = light ]; then light=--light; fi
    python3 tools/test-settings.py "$iso" $light --pointer --captures "build/settings-$mode"
    python3 tools/test-desktop.py "$iso" --session --launcher --windows
    python3 tools/test-desktop.py "$iso" --session --glass "$mode" --captures "build/settings-glass-$mode"
    python3 tools/test-design.py "$iso" --session --glass $light --captures "build/settings-design-$mode"
done
python3 tools/test-installer.py build/loricaos-v2-settings-dark.iso \
    --desktop --session --lifecycle --settings --documents
```

Both themes passed the 12-page keyboard walkthrough, search, restart
cancellation, theme change, panel samples and reopen at all three sizes.
For different media, use `--size 800x600` or `--size 1920x1080` without
`--pointer`. At 1280×800 the pointer run also exercised all glass modes,
accent, wallpaper presets and a real file selection, the two volume controls,
clock, terminal scheme, changing theme under an open Files window and signing
back in. Both builds passed session, launcher, window, Calculator and Setup
checks, 12 app glass checks and all seven dock icon comparisons.

The plaintext x86-64 UEFI install changed the new account to Light, rebooted
without the ISO, checked Settings and both panels, and verified the theme
file and saved document bytes offline. Use `--code` and `--vars` for local
OVMF paths. Host tests covered separate homes, short reads, panel snapshots,
malformed values and PCM gain. No second real installed account, encrypted
install, physical audio output, connected hardware, ARM64 or optional-app
runtime qualification in this pass. Networking and diagnostics are next.

| Local preview | SHA-256 |
| --- | --- |
| `build/loricaos-v2-settings-dark.iso` | `9559c35666fdb62dbe9b9501f52b1e52d0eddd68f3548b42635e72a9876819d6` |
| `build/loricaos-v2-settings-light.iso` | `a1cfafe3cde6b97525a37cdf7cf21411cfd06c44363851bf1c90652b19b27ccb` |

## 08.5 · Networking

[Dark, local network](v2-network-dark.png) · [Light, no adapter](v2-network-light.png)
· [Network Manager and Settings handoff](v2-network-clients.patch)

This is the networking portion of the pass, not System Monitor or full
hardware qualification. The preview uses the Settings kernel unchanged
(`fe3316edc85e63a1f4bebc803fac2f0b2e86154556c59f8e75a42151cfd16ed6`).
No driver, capability policy, release pin or DHCP source change.

### What changed and why

- The previous Network Manager said **Connected** after a virtual cable
  disconnect because `eth0` still had an address. Aegis netcfg returns
  the MAC, IPv4 address, mask and gateway. It does not report carrier,
  interface type or internet reachability. AX200 can also register as
  `eth0`. The console tools no longer infer UP or RUNNING from IPv4.
- Glyph's `network.h` reads the interface and cached Wi-Fi list. The shell,
  Network Manager and Settings use the same interpretation. Wi-Fi association
  is separate from address assignment. Neither background refresh nor
  opening a page starts a radio scan or contacts an internet endpoint.
  Refresh and Rescan are separate actions. Explicit radio operations still
  use the existing synchronous API. A reported join and a requested DHCP
  restart are not a lease.
- Network Manager uses an adaptive two-column window, paged Wi-Fi results
  and a monotonic refresh deadline. `Ctrl+C` copies interface configuration
  and listed resolvers, including the MAC, but no SSIDs or passwords. Review
  this text before sharing it. On the live image Settings was denied its
  network query; it explains that limitation and opens Network Manager
  rather than implying missing hardware or changing permissions.
- Restricted QEMU DHCP assigned `10.0.2.15/24` without a gateway. The DHCP
  client still wrote fallback resolver entries. Chronos treated that file
  as proof of a route, producing `ARP resolve timeout for 0.0.0.0` followed
  by `chronos: sendto failed`. It now waits for a configured route to its
  numeric destination. The timeout disappeared on the same local-only
  network. This is not evidence of a successful internet time sync.

### Reproduction

Use a disposable component mirror **after** [Pass 08](#08--settings), the
matching development Glyph and shell worktrees, and a fresh SDK. The app
repositories were not attached. Replaying the combined patch from the parent
of `lumen-netman` and `lumen-settings` and rebuilding both produced stripped
ELFs identical to the staged binaries. Use the [source build](desktop-distribution.md)
and rebuild `ip` (also installed as `ifconfig`), Chronos and DHCP in the
server base; do not mix old userland with new source. The previous base
contained an older DHCP executable that exited when there was no adapter;
the current source waits. The comparison does not isolate changes to DHCP
from that difference. The preview overlay verified 18 packages, 74 files.

```sh
patch="$PWD/docs/v2-network-clients.patch"
(cd "$COMPONENT_ROOT" && git apply --check "$patch" && git apply "$patch")
make -C "$COMPONENT_ROOT/glyph" test-network
make -C "$COMPONENT_ROOT/lumen-netman" test GLYPH_SRC="$COMPONENT_ROOT/glyph" \
    TEST_FONT="$COMPONENT_ROOT/lumen/assets/LoricaSans-Regular.ttf"
python3 user/tests/network/run.py
python3 tools/test-network.py build/loricaos-v2-network-dark.iso \
    --start-down --captures build/net-delayed
python3 tools/test-network.py build/loricaos-v2-network-light.iso \
    --captures build/net-normal
```

`tools/test-network.py` needs Python 3.11+, `python3` on PATH, QEMU x86-64
with user networking and `guestfwd`, and a manual sign-in preview. It uses
no host disk, bridged interface or public test service. The guest uses curl
to download and return a known 65,536-byte object via a local stdio fixture.
The fixture compares all bytes. The two link schedules start with the NIC
enabled or disabled, then disconnect and reconnect it after DHCP. For a
single case use `--model none`, `virtio-net-pci`, `e1000`, `rtl8139` or
`vmxnet3`. `--ui-only` omits the transfer. `REVIEW` means the functional
checks passed but QEMU produced diagnostics; inspect `qemu.log`. A nonzero
exit indicates a failed check. The matrix continues to the other adapters
without silently retrying. Keep each run in a different capture directory.

The final two runs above returned **nonzero for delayed DHCP** (VirtIO
download timed out after acquiring an address) and **zero for normal
startup**. VMXNET3 returned the complete object but produced QEMU warnings
in both. The other cases passed. This is not a clean networking sign-off.

| QEMU 11.0.2, x86-64 | Observed on the network previews |
| --- | --- |
| No NIC | No interface, no lease. Network Manager closes normally. |
| E1000, RTL8139 | DHCP on both schedules, link cycle and exact HTTP round trip. |
| VirtIO | DHCP and exact HTTP round trip observed on both schedules, but the first HTTP connection intermittently timed out on repeat boots. Also reproduced without toggling the link. |
| VMXNET3 | Same bytes returned, but repeated `Slirp: Failed to send packet, ret: -1` diagnostics on the old and new builds. No root cause assigned. |
| Desktop | Network Manager and Settings opened at 800×600, 1280×800 and 1920×1080 in both themes. Quick Controls launched Network Manager at 1280×800. Both themes passed app glass and desktop session checks. |
| Host fixtures | Route selection, console output, Wi-Fi list changes, selection through refresh, join failure, DNS parsing and layouts. No physical radio. |

**VirtIO follow-up:** after a valid DHCP address and the `No gateway`
local-only state, `curl` to the on-subnet fixture sometimes timed out
before the first request reached the helper. The same download could
succeed on a second attempt without restarting DHCP or changing settings;
the returned bytes matched. A separate control without an unplug also
failed. Check the guest terminal, `network.log`, `qemu.log` and `fixture.log`
together. A started helper with no request is different from a partial
transfer. This evidence does not isolate a driver, TCP, QEMU or host cause.
In a paired control (three cold boots of the [previous Settings ISO](v2-virtio-settings.png)
and three of the [network ISO](v2-virtio-network.png), two separate
downloads per boot), both images completed the first download twice and
timed out once. Each second attempt returned the expected bytes. The same
symptom occurred with the new desktop on the previous server rootfs.
This is not a failure-rate estimate. Keep this case open even if a later
run is green.

To repeat that control, start with the link up. Use the same restricted
QEMU fixture as `tools/test-network.py`, open Terminal after cycling the
link, and run `curl -m 8 -o t 10.0.2.100/sample` twice, eight seconds apart
plus typing time. Then use `curl -m 8 --upload-file t 10.0.2.100/verify`.
The paired run recorded **both** downloads separately; the normal matrix
instead fails on the first incomplete round trip.

### Hardware follow-up

Use the same known-good kernel and one adapter at a time. Record the board,
adapter model, firmware, ISO and kernel hashes, DHCP server, boot log and
timestamps. Compare the previous image and the candidate on the same setup:
absent device, boot unplugged, plug in, acquire a lease, local file round
trip, unplug, reconnect, renew and restart. Compare `ip addr`, `ifconfig`,
Quick Controls and Network Manager at each step. Separate configured DNS
from working resolution and check both local-only and routed networks.
For AX200, also test empty results, explicit rescan, cancellation and a join
on a lab network; record association and address acquisition separately.
Do not collect passwords in logs. Test sustained load, loss and repeated
cycles before promoting any device. Physical Ethernet, Wi-Fi, real DNS/NTP,
ARM64 and long-duration behavior are unqualified. Reproduce any suspected
driver fault on a pinned baseline and get kernel approval before editing.

| Local preview | SHA-256 |
| --- | --- |
| `build/loricaos-v2-network-dark.iso` | `e074e7d0a9503915926b0548f1e0d97a571860b1fd38cd14536226d74d67e29e` |
| `build/loricaos-v2-network-light.iso` | `d8001c85df32e74280c548b7a7d17a5c0424b68202a05a06902bb02554141ab9` |

## 08.5 · Diagnostics

[Processes, dark](v2-monitor-dark.png) · [Processes, light](v2-monitor-light.png)
· [Failed service](v2-monitor-failure.png)

**Desktop scope complete, not driver or release qualification.** These
previews include the [networking work](#085--networking) and the identical
Aegis ELF. They are local, unsigned candidates, not new package pins.

### What changed

- Vigil publishes `/run/vigil.status` by replacing a complete snapshot at
  startup and after service state changes. Each tab-separated row is name,
  state, PID (0 if absent), supervisor restart count and last failure (`-`
  if none). Services excluded by the boot mode or command line are omitted.
  Running means a supervised PID, not a health check. Completed one-shots
  are distinct from failures and exhausted restart budgets. A service may
  be running again and still have a last failure. No command lines or
  environment are included. Existing logs and restart policy are unchanged.
- `vigictl status` now prints that snapshot to the caller's terminal instead
  of asking PID 1 to print to its console. The System Monitor Services tab
  reads the same snapshot, lists problems first and opens automatically
  when a problem is present at launch. The tab does not control services.
  A missing snapshot is unavailable, not “all healthy”.
- The old monitor listed only itself. The candidate adds `PROC_READ` to
  **System Monitor only**. This is broader than a process count: on Aegis
  it permits cross-process inspection and signaling. Review the package
  policy alongside the source before publication. The UI limits End Process
  to same-user targets other than itself, its parent, init and init's direct
  children. It defaults to Cancel and rechecks PID, name, parent and UID
  before requesting SIGTERM. This is not a kernel process identity handle.
- Physical memory used is `MemTotal - MemFree`. Per-process `VmSize` is
  virtual address space. Up to 60 real samples of memory used and visible
  task count are plotted relative to each series' peak. No CPU utilization
  or resident-memory estimates. Use `1` / `2`, `Ctrl+F`, arrows, `Ctrl+C`,
  Space to pause, `R` to refresh and `K` to review a termination request.
- Settings now puts exact page names ahead of keyword matches. Previously
  searching for `system` and pressing Enter selected Storage via `filesystem`.

### Reproduction and evidence

The two client repositories are separate from this worktree. Start with
the source mirrors **after the networking handoff** above. Apply the
[System Monitor](lumen-sysmon-pass085.patch) and [Settings](lumen-settings-pass085.patch)
patches **inside** their respective repos. Use the matching development
Glyph SDK, not the published SDK. Rebuild `vigil` (static) and `vigictl`
in the server base, then reassemble with both rebuilt client packages.
Both patches replayed cleanly and reproduced the staged stripped binaries
and policies byte for byte. Roll back the pair of clients and base together
by using the earlier networking image.

```sh
os=$PWD
for app in lumen-sysmon lumen-settings; do
    patch="$os/docs/$app-pass085.patch"
    (cd "$COMPONENT_ROOT/$app" && git apply --check "$patch" && git apply "$patch")
done
make -C "$COMPONENT_ROOT/lumen-sysmon" test GLYPH_SRC="$COMPONENT_ROOT/glyph" \
    TEST_FONT="$COMPONENT_ROOT/lumen/assets/LoricaSans-Regular.ttf"
sh tools/test-vigil-launch.sh
sh tools/test-vigil-diagnostics.sh
python3 user/tests/network/run.py
python3 tools/test-monitor.py build/loricaos-v2-diagnostics-dark.iso --captures build/monitor-dark
python3 tools/test-monitor.py build/loricaos-v2-diagnostics-light.iso --captures build/monitor-light
```

For a **separate disposable test image only**, add a
`/etc/vigil/services/monitor-check` directory to a copy of the base before
assembly. Give it a `policy` file containing `oneshot` and a `run` file
containing `/bin/monitor-fixture-missing`, a nonexistent executable.
Run `python3 tools/test-monitor.py "$FAILURE_ISO" --failure --captures build/monitor-failure`.
The guest opened on Services with `monitor-check` marked Failed, status 127.
Copying the row, pasting into Editor, saving and checking both the name and
status in Terminal passed. `vigictl status` showed the same failure.
The fixture is absent from the normal previews.

On the diagnostics builds before the final Settings search-order change,
both themes passed the desktop session, launcher, window and glass suites.
The dark image also passed graphical installation to a throwaway disk,
two disk-only UEFI logins, changed password, document integrity and Settings
persistence across reboot. Separate guest checks confirmed an intentional
Calculator exit after confirmation and a dock restart with no false failure.
The test fixture and screenshots above use that same System Monitor build.

After the search fix, `tools/test-monitor.py` passed in dark and light at
800×600, 1280×800 and 1920×1080. Each run searched for `system`, opened
System Monitor from Settings, checked pause and resume, filtered processes,
cancelled termination, copied a service row and returned to Settings.
An earlier 1920×1080 light run timed out closing Settings. The test now
captures the returning window before sending the next Escape instead of
assuming the compositor has restored focus when the client logs its exit.

The final 1280×800 builds passed the no-adapter check (light) and delayed
E1000 DHCP, link cycle and unchanged 65,536-byte round trip (dark). The
light build also passed the 12-page Settings, search, cancel, theme and
reopen test. These targeted checks do not supersede the earlier four-NIC
matrix or close the two outstanding adapter observations.

```sh
python3 tools/test-network.py build/loricaos-v2-diagnostics-light.iso --model none
python3 tools/test-network.py build/loricaos-v2-diagnostics-dark.iso --model e1000 --start-down
python3 tools/test-settings.py build/loricaos-v2-diagnostics-light.iso --light
```

| Local preview | SHA-256 |
| --- | --- |
| `build/loricaos-v2-diagnostics-dark.iso` | `7b1fca44ab717c9b4db153f490c5f5beb07c44a40e31038c8f7fd9a09346ef62` |
| `build/loricaos-v2-diagnostics-light.iso` | `594af5f53d4e73b49bc4ffbf917612b9afa623f58dd9204044f170cbdf8b4ea0` |

## 09 · Catalog

[Calendar](v2-catalog-calendar.png) · [Tunes](v2-catalog-tunes.png) ·
[Images](v2-catalog-images.png) · [Video](v2-catalog-video.png) ·
[Offline reader](v2-catalog-offline.png) · [Optional games](v2-catalog-games.png)
· [Client changes](v2-catalog-clients.patch)

**Complete for the x86-64 desktop preview.** The normal images contain
the same 18-package selection as Diagnostics. No Aegis changes. The kernel
ELF extracted from each ISO matched the Diagnostics baseline. Compared the
six updated application packages and Dock against their files inside both
ISOs. Neither contains the optional executables or the local test catalog.

### Client behavior

- Files now hands common movie extensions to Video instead of Text Editor,
  honors saved overrides, and offers Video in Open With. Dock resolves the
  Video title to its packaged artwork rather than a letter tile.
- Glyph's `media.h` supplies the adaptive window, chooser, drop handling,
  keyboard and pointer controls and decoder worker lifecycle. Images opens
  PNG/JPEG/BMP, fits, zooms, rotates, pans and browses siblings. Tunes and
  Video use the same per-user playback level as Settings. Space plays or
  stops, `R` restarts and `+` / `-` adjust the software level. Stop cancels
  production; audio already in the device can drain. No hardware mixer,
  seek, pause or global device-stop capability was added.
- Video schedules frames against the audio clock when available and
  continues on monotonic time when the audio ends early. Tunes uses a
  worker with a cancellable PCM callback instead of treating child exit
  as proof of successful output. Aegis can accept writes without an HDA
  device, so the clients also check `/proc/hda`. With no device, Video
  plays silently and Tunes reports output unavailable.
- Calendar uses `$HOME/.calendar` in its existing format. `Q` is ordinary
  text. Arrows cross month and year boundaries. Enter saves, Escape
  reverts or closes, Ctrl+T selects today. Leaving a dirty note offers
  Cancel, Discard or Save. Replacements use Glyph's staged writer; unreadable
  or externally changed contents are not silently overwritten. Calculator
  adds keyboard power and bit operations, Ctrl+U even in hex, and fixes
  unary operations on the right side of a pending integer expression.
- Feeds opens without contacting subscriptions. Explicit refresh polls one
  bounded curl transfer without blocking the reader; failures preserve the
  in-memory article list. There is no persistent article cache. Curl now uses
  normal certificate verification; public HTTPS requires working CA roots and
  time. 2048 adds one-move undo, Snake waits for input before starting and
  pauses on focus loss, and Minesweeper supports keyboard reveal and flagging.

### Evidence and reproduction

The ten external app repos were not attached. Apply the handoff in the
**parent directory** of those source trees, after the previous passes. Use
the matching development Glyph, Lumen and `citadel-dock`, not the old SDK
pins. Replaying the patch against clean Pass 08 client mirrors and rebuilding
reproduced all ten stripped application executables byte for byte. The two
08.5 client patches do not touch these ten apps. No upstream repos, package
versions, public feeds or release hashes were changed. For rollback use the
Diagnostics images and their matching SDK and clients together.

```sh
patch="$PWD/docs/v2-catalog-clients.patch"
(cd "$COMPONENT_ROOT" && git apply --check "$patch" && git apply "$patch")
make -C "$COMPONENT_ROOT/glyph" test TEST_FONT="$COMPONENT_ROOT/lumen/assets/LoricaSans-Regular.ttf"
python3 tools/test-desktop-packages.py
```

Use the [source package procedure](desktop-distribution.md) to produce
`CANDIDATE_PACKAGES` (only the 18 desktop archives) and `CATALOG_PACKAGES`
(including the four extras). The second directory is only required for the
optional workflow. The host needs QEMU, e2fsprogs, Python 3.11+, FFmpeg with
the lavfi sources and MP3 encoder, and Chancery for the optional catalog.
The following are Linux build commands. This run used macOS/arm64, local
x86-64 musl workspaces, FFmpeg 6.1.2 guest libraries, GNU make and the
existing preview lab's pinned kernel and ESP inputs. The two new fixture
rules ran in that lab against its already staged candidate overlay.

```sh
make session-test-media CANDIDATE_PACKAGES="$CANDIDATE_PACKAGES"
make catalog-media-test catalog-optional-test \
    CANDIDATE_PACKAGES="$CANDIDATE_PACKAGES" CATALOG_PACKAGES="$CATALOG_PACKAGES"
for theme in dark light; do
    for size in 800x600 1280x800 1920x1080; do
        python3 tools/test-catalog.py "build/session-test/$theme-$size.iso"
    done
    python3 tools/test-desktop.py "build/session-test/$theme-1280x800.iso" --session --glass "$theme"
    python3 tools/test-desktop.py "build/session-test/$theme-1280x800.iso" --session --launcher --windows
done
python3 tools/test-catalog.py build/catalog-test/media.iso --media
python3 tools/test-catalog.py build/catalog-test/media.iso --media --audio
python3 tools/test-catalog.py build/catalog-test/optional.iso --optional \
    --code "$OVMF_CODE" --vars "$OVMF_VARS"
```

**Do not distribute the fixtures.** `media.iso` adds synthetic files to a
copy of the live home. `optional.iso` has its own temporary catalog trust
anchor, offline source and public pool; no test signing key goes into the
image. The test creates its own disk. `--captures DIR` retains screenshots.

- Glyph tests passed with UBSan, including cancellation, incomplete WAV,
  failed writes, sample expansion and media gain. The Calculator host suite
  covered eight layouts and keyboard actions. Calendar's host test covered
  2000 vs 2100, leap days, month/year transitions, conflict, edit and delete.
  For `lumen-calendar/tests/dates.c`, compile with `-Isrc`, Glyph's header
  directory, `document.c`, `-ffunction-sections` and `-Wl,--gc-sections`
  (`-Wl,-dead_strip` on macOS); pass an empty temporary directory to the test.
- Calendar and all three idle media windows passed in both themes at all
  three resolutions. Both final images passed the 12-client glass suite.
  The launcher, session and tiling suites passed in both themes before
  the Dock title mapping change. Calculator and Setup passed the dark
  design suite. The final Dock displayed the Video icon on the compact
  screen, and all seven pinned icons matched the pixel references in
  both themes (672 partially covered pixels each).
- The media test used a five-second 320×180 MPEG-4 clip with three seconds
  of AAC, plus mono PCM WAV, MP3, PNG and invalid files. The 640×360 image
  matched every RGB pixel at 100%. The test exercised chooser cancellation,
  rotation, replay, stop, software volume and closing during a fresh load.
  Emulated HDA produced both expected tones in the recorded PCM. All 60
  frames were queued with and without HDA. The HDA run scheduled 36
  against the audio clock with a maximum observed lag of 28 ms; the last
  frame timestamp was 4,917 ms. This measures worker scheduling,
  **not** speaker-to-display latency. QEMU's file backend warned that
  microphone input was unavailable; recording input was not under test.
- On a fresh UEFI installation, Herald synced a local Chancery catalog,
  installed Feeds and all three games, removed them, and installed them
  again on the same disk. Each was launched and exercised after both
  installs. Offline checks compared presence and absence of package records,
  executables, descriptors, policies and ownership files. The exact Calendar
  note survived across all stages. A separate restricted E1000 guest read
  one RSS item from a local HTTP fixture. These are optional first-party
  system packages, not a test of third-party publication or public delivery.

Physical audio, large or offset A/V streams, sustained playback, real
HTTPS feeds, production delivery, a clean Linux build and ARM64 still
require qualification. The earlier networking follow-ups remain open.

| Local preview | SHA-256 |
| --- | --- |
| `build/loricaos-v2-catalog-dark.iso` | `f7c47a288bbc88b012d5c84c5e7ac51fe0319b3ec65f322940a3e9ef1e1e5874` |
| `build/loricaos-v2-catalog-light.iso` | `6aa88dca521f24c97193d5cbfb020e9721e3366496d7c082d3540ad577a4b684` |

## 10 · Platform qualification

[Build, install and debug Milestone; repeat platform tests](v2-platform.md).
All results below are local preview results, not new support promises.
No Aegis edits, release pin changes, pushes or catalog publication.

| Target | Boot and workload | Persistence and restart | Decision |
| --- | --- | --- | --- |
| x86-64 desktop | Both manual-login ISOs: Calendar and media. Dark: installed, signed in, Files → Editor, terminal job control | Two disk-only UEFI boots. Changed password and exact bytes of original and revision verified | Reference preview; not distribution-qualified |
| x86-64 server | Text installation, authenticated console, pipelines and foreground interrupt | Two disk-only UEFI boots; changed password and file verified. Cancellation and second-disk checks passed on both x86 profiles | Reference preview |
| x86-64 microVM | Extracted the PVH bundle; serial login, `uname`, write, `sync`, `cat` | Two independent QEMU processes, same writable disk copy; exact `servernote` line and `e2fsck -fn` passed | QEMU only; not Firecracker or cloud-hypervisor |
| Linux-hosted LSA | Published LSA 1.3.0 distro, patched host launcher, three QEMU invocations. Host saw 0 and 23 | `lsa cp` in, guest wrote a second file, fresh boot read it, `lsa cp` out and host `cmp` passed | Offline QEMU backend only; not an LSA v2 release |
| ARM64 server | Fresh live setup and console, then separate disk setup, shell and coreutils | `servernote` survived cold boot; offline filesystem **failed** | Experimental; no process-group job control |
| ARM64 desktop | Fresh live setup and Bastion, then separate disk setup, sign-in, Overview → Editor | Seven saved bytes verified on disk; Editor reopened `armnote` after restart. Offline filesystem **failed** | Experimental; not a physical input or storage qualification |
| Pi 5 | Native kernel and SD image built; final partition read back | No flash, board boot, workload or restart test | Build only |

### Test boundaries

macOS 27.0.1 arm64, QEMU 11.0.2 software emulation and e2fsprogs 1.47.4.
The x86 previews use q35, `-cpu max`, two vCPUs, 1536 MiB, standard VGA,
VirtIO entropy and a fresh VirtIO test disk. The live boot used BIOS;
installed boots used EDK2 with private variables and no ISO. The server
base, Setup, slots and recovery image come from the previous preview lab;
`stsh` was rebuilt. The 18 components were rebuilt together, not fetched
from production. Wiping a development machine and installing a released
distribution has **not** been tested.

The microVM uses a different, released kernel and 512 MiB. The old
documented invocation panicked before init on the default emulated CPU.
Adding VirtIO entropy fixed that boot. The packer also restores the missing
zero tail before using an ISO module as a disk. A 20,426,752-byte trimmed
module expanded byte-for-byte to the 46,137,344-byte server filesystem.
The final bundle was built from the server ISO's actual module and the
extracted disk matched the source. An install-module comparison had
matching descriptors and verified both digests, but different filesystem
timestamps; do not claim reproducible ISO bytes.

LSA used a disposable Alpine Linux 6.12.115-0-virt **aarch64** host under
QEMU, running QEMU 10.0.0 x86-64 TCG, GNU timeout 9.7 and debugfs 1.47.2.
The [launcher patch](lsa-pass10.patch) is against `LoricaOS/lsa`
`fc5d1657884223ebd343bbf15fd86cb8cbaa991f`. It adds opt-in offline
`LSA_BACKEND=qemu`, leaving Firecracker the default. Tested distribution
SHA-256 `28370b2e3848b8af8219797eee31c8c7f3703656ebbf151a36f5eba51eed880e`.
The guest kernel and init belong to that distribution. Do not substitute
the OS microVM kernel or infer a KVM, network or upstream launcher pass.

### ARM64 findings

![Editor after the second ARM64 disk boot](v2-platform-arm64.png)

QEMU `virt,gic-version=3,acpi=off`, Cortex-A72, 2048 MiB, EDK2
`edk2-aarch64-code.fd`, VirtIO MMIO entropy, VirtIO PCI disk and, for
desktop, GPU, keyboard and mouse. Account setup used PL011; graphical
sign-in used VirtIO keys. Alt+Space did not open the editor workflow
reliably via VirtIO. The successful run sent ESC-space, the search text,
the note and Ctrl+S via serial. Both full live ISOs passed the RAM-only
test. Separate kernel-only ISOs mounted copies of the **full** ext2 disks.
The test stops QEMU after explicit flushes; it is not a clean shutdown test.

- `tools/build-arm64-release.sh` now uses the verified release ELF and
  pinned Limine, reuses one server build and runs without host `chown`.
  The refreshed compiler wrapper exposes GCC's `stdatomic.h` after musl
  headers. Missing tools or failed builds stop assembly instead of silently
  reusing an old binary. The last build used a fresh static musl 1.2.5
  sysroot, `aarch64-elf-gcc`, 62 coreutils programs and the `[` alias,
  plus cached ARM64 BearSSL 0.6, curl 8.5.0 and FFmpeg 6.1.2 builds.
  Both architecture package checks covered 19 packages including the
  meta-package, 74 matching paths, owners and non-executable payloads.
- On the published ARM64 1.6.0 ABI, `dup` is routed to `dup2`,
  process-group calls are incomplete and `sync()` did not persist the
  account or a shell-created file. `stsh` now duplicates directly above
  stdio via `F_DUPFD` and reports no job control **only** on `ENOSYS`
  from the process-group probe. First-boot setup checks marker writeback.
  The [coreutils handoff](coreutils-pass10.patch) uses Aegis's checked
  filesystem-wide `fsync` for the `sync` command. This does not fix every
  application that calls `sync()` directly.
- Both pristine disks passed `e2fsck -fn`. After restart both returned
  **status 4**; inode 105 (server) and 170 (desktop) were the original
  `/etc/aegis/caps.d/configure` files. This resembles the [Pass 03
  deletion-time issue](#03--desktop-distribution); no kernel change,
  repair or suppression was attempted. Vigil also reported that it could
  not rotate its persistent log. Review the ARM64 syscall mappings and
  ext2 changes with the kernel maintainers before promoting these images.

**Pi 5 is separate.** Built the native image from a disposable, unmodified
archive of Aegis `v1.6.0` (`5e0d385b8b6aa6b8fdda28119e98511d1ee59037`),
`full_defconfig`, kconfiglib 14.1.0 and the Homebrew `aarch64-elf` tools
under the cross-tool names used by `Makefile.pi5native`. The linker warned
of an RWX load segment. Kernel SHA-256
`1e1b5cda0ca4d41ce870bfd8962ac3a0b759aff9dc50606232762979f39168bc`.
Used the 21,164,032-byte ARM64 desktop initramfs and the DTB/overlay from
`raspberrypi/firmware` `12de368723b8825d0b06e2227ada0fa5680b55b0`.
The Linux packer verified the files in the final FAT32 partition, starting
at sector 2048. It refused a bad cached DTB and an existing output path.
No physical media were accessed. The RAM-backed root is not persistent.

### Developer workflow and regression checks

The sample is built outside Glyph using the extracted SDK. The development
SDKs are not public releases despite the `1.2.3` label.
The unstripped ARM64 binaries first differed by the sysroot paths in their
debug sections. Keeping separate host symbols fixed the packaged output.
Two fresh sample directories per target gave identical `.hpkg` bytes,
including a separately built ARM64 sysroot. The host debug binary resolved
`main` with `addr2line`. ARM64 sample packaging is **not** a guest app test.

| Host cross-build input or result | SHA-256 |
| --- | --- |
| x86-64 SDK archive | `d3e47c248bf2ec10325f80cbfa319038af5a6d059f1efaeded2112f730f0311c` |
| ARM64 SDK archive | `baee0fca4f34962c31e1205a73402195713367b27184b0c05d636601bf655af5` |
| x86-64 Milestone | `77023c4757600d7486130c2044d47f6e00eba84c73859cabb9d14285c20fb22f` |
| ARM64 Milestone | `30738583a96dcb23788ddb44ceb690e702bec70bf68194378da9156decc949ea` |

**Fresh Linux SDK build.** An isolated Alpine x86-64 Linux 6.12.115 VM
under QEMU (4 vCPUs, 3 GiB, GCC 14.2.0, Python 3.12.16) built musl
1.2.5 from the checked archive, then the four Glyph libraries and SDK.
The initial run exposed musl's glibc-only wrapper auto-detection. The
next link needed Alpine GCC's `libssp_nonshared.a`. The builder now
requests the GCC wrapper explicitly and copies that compiler support
archive if provided, without putting host `/usr/lib` on the search path.
Two app builds in different directories against the extracted SDK
produced the same package, SHA-256
`ffc1e4ea568fb31cf03be94df6b1c1f7e3ccd978d2c9c324f6add32806160d30`.
Exported the archive, compared it to the file read back from the test
catalog with `debugfs` and checked the guest interpreter and sole dynamic
dependency (`libc.so`). This is a different compiler from the macOS
cross-build, not a claim that changing toolchains preserves bytes.

Both x86 packages (macOS cross-build and fresh Linux build) ran on
separate installed guests with isolated Chancery catalogs. Verified
`0 → 1 → 2 → 3 → 2`, relaunch after reboot, removal
and reinstall, retained user state and the exact package hash, payload,
owner list and absence of a policy. The SDK ISO rule used the staged
manual-login base in the macOS lab. This was not a clean build of all
LoricaOS prerequisites or an independent contributor test.

An optional catalog regression hit signal 11 on the first Minesweeper
reveal after reinstall. The [follow-up patch](lumen-minesweeper-pass10.patch)
applies **inside** `lumen-minesweeper` after Pass 09. It marks a cell when
queued so each cell occupies at most one stack slot. UBSan host tests
passed from all 81 starting cells with and without a flag. A separate
loaded run interrupted Herald before its conditional `sleep` started;
the test now allows longer for disk writes. The rebuilt fixture passed
install, remove and reinstall for Feeds and all three games. Neither
fixture goes in a default image.

The [workflow generator](../tools/component-workflows.py) replaces the
copied musl recipe with an immutable OS checkout. It covers the 21 common
workflows, Video's explicit FFmpeg exception, Glyph and coreutils. Seven
attached repositories were updated; use the generator for the other 17.
Replayed its patch and compared it with write mode on a disposable mirror;
all 24 matched. Unknown edits were refused. `actionlint` 1.7.12 passed
on those 24 workflows and the OS workflow. No remote jobs were run.
The ARM64 job records sibling source revisions, not a release source lock.
Host tests included Glyph with UBSan, 26 shell tests, auth migration,
Vigil diagnostics and launch, the musl patch checks, seven package tests,
two disk-expansion tests and the candidate-isolation fixture.

### Network rerun

`tools/test-network.py --model all`, both initial link states on each
final 1280×800 ISO. Each complete transfer returned 65,536 identical bytes.

| Emulation | Dark up | Dark delayed | Light up | Light delayed |
| --- | --- | --- | --- | --- |
| No NIC | Absent | Absent | Absent | Absent |
| E1000, RTL8139 | Pass | Pass | Pass | Pass |
| VirtIO net | Pass | Pass | Pass | **Failed before GET** |
| VMXNET3 | Review | Review | Review | Review |

VMXNET3 returned the bytes but QEMU logged Slirp packet-send warnings.
The failed VirtIO helper started and closed without receiving a request.
All four corresponding VirtIO runs on the previous Catalog images also
missed the download in this session. No failure-rate, theme, driver or
physical networking inference. Keep [Ethernet and Wi-Fi](#hardware-follow-up)
separate and untested.

### Local preview artifacts

All paths below are under `build/`. No release files or published locks
changed. The x86 kernel is the unchanged Pass 09 preview ELF
`fe3316edc85e63a1f4bebc803fac2f0b2e86154556c59f8e75a42151cfd16ed6`.
ARM64 and microVM use the distinct verified [1.6.0 assets](../tools/kernel.sha256).

| File | SHA-256 |
| --- | --- |
| `loricaos-v2-platform-dark.iso` | `4b74a94b63f563595fa0502321f10d16dfcee085527c179dfa6dc9e0f7db8964` |
| `loricaos-v2-platform-light.iso` | `38911a2be7e09a9d6f2b475c9a49ed3dc8d519e6d3fb10098787757faa71b57a` |
| `loricaos-v2-platform-server.iso` | `f05bc0e1507694d403867e52d6c5c06c1adb578feaddf311abcdf302a2b1afea` |
| `loricaos-v2-platform-microvm.tar.gz` | `127ecf9554bc32301afc4eb70175488dc433c601acad0a6c367d4ff91abe1b13` |
| `loricaos-v2-platform-arm64-desktop.iso` | `0506103f4a5d9ed84f6f2b730158004e91eaf101e20b405afa5ea3b6cca814c3` |
| `loricaos-v2-platform-arm64-server.iso` | `03b40dfcff4e8e60e71fba123ebbbc601116eaeccdd1513058b79c4be0b1bd8b` |
| `loricaos-v2-platform-pi5-untested.img` | `9312a585cd2301e03955e072c0282f465ed4cfbd94ee6eaa27c316a79d0d60ce` |

Disk test inputs under `v2/platform/arm-preview/build/`:

| File | SHA-256 |
| --- | --- |
| `arm64-desktop/boot.iso` | `95cc3c6d74e37086c029d6b84df30441d504c44b21249e83578c8014eb4410ad` |
| `arm64-desktop/rootfs.ext2` | `ee50447e407f8f9b0e29b638af10b6e46709bdea50f047605ab31b4b29d962e2` |
| `arm64-server/boot.iso` | `825a427a0324db0d586e373577e7e2a7f71ec06a28d9315e18cb9d4a0a442487` |
| `arm64-server/rootfs.ext2` | `a21fa1fb68b31c0db18f7cf36fd7aa100ed245a4c02de2acbebbc3f142e53103` |

Rollback: use the unchanged Catalog preview and its matching SDK on x86.
Discard test disks and standalone fixtures; do not reuse test trust anchors
or move partially qualified ARM64 disks into production. Lantern and
self-hosting remain optional and were not exercised.

The two **test-only** fixtures under `build/v2/catalog/lab/build/catalog-test/`
were `media.iso` (`d5d346bbe9f107676c4c6fae7d931d056ac1447e06bcbcb24b1c24769c8839f7`)
and `optional.iso` (`1699d175660d3180e26c5739f42064282311e4745e5b1b59569d21d37e2e5f20`).
Verified that both carry the normal preview's six changed client binaries.
The four archives in the optional pool matched the tested local packages.

## 11 · Release preparation

**Decision: hold publication.** Reviewed on 2026-12-13 UTC, LoricaOS
`b302c30` plus local worktree changes. Kept [1.6.2 instructions](getting-started.md)
separate from the [preview guide, platform matrix and recovery notes](v2-release.md).
No tag, version, trust anchor, kernel, lock, hosted site or catalog changed.
The [release checklist](release-review.md) includes an unapplied four-repo
handoff, stop conditions and rollback responsibilities. The outside tester,
publisher and named rollback owner are **unconfirmed**. No approval inferred.

### Public downloads and sites

- GitHub still reported [v1.6.2](https://github.com/LoricaOS/LoricaOS/releases/tag/v1.6.2)
  as latest. Downloaded the two ISOs, microVM tarball and checksum list
  again. All four sizes and SHA-256 values matched the API; the three
  payloads matched `SHA256SUMS-1.6.2.txt`. Both ISOs contained
  `/etc/lorica-version` = `1.6.2` and the Aegis 1.5.1 release ELF.
  No new microVM run for this older public archive.
- Repeated the public guide from two empty directories. Used the documented
  QEMU arguments with a headless monitor and scripted keyboard instead of
  a host window. Desktop auto-signed in, About showed 1.6.2, `Ctrl+Alt+T`
  → `pwd` showed `/home/live`. Server accepted `live` / `live`, showed
  the same home and printed `1.6.2`. The live docs instead named unversioned
  downloads, expected a greeter, and offered unqualified hardware advice.
- The live [community](https://loricaos.org/) and [demo](https://loricaos.org/try/)
  HTML matched `a9dfeb4`. All five downloaded runtime assets matched the
  site builder's SHA-256 pins: **49,328,021 bytes** before transport
  compression. The ISO was identical to the published desktop. Retained
  that explicit version. No browser VM boot, input, stop or restart claim.
  [Commercial site](https://loricaos.com/) timed out from this host;
  reviewed its source, not its deployment.
- Applied the patch to exact source exports. `mkdocs build --strict`
  (1.6.1), `bash tools/build-pages.sh` with the checked runtime cache,
  local link/image checks and comparison of all three proposed download
  links to actual assets passed. Rendered Community, Try, Getting Started
  and Enterprise locally at 375 and 1280 px: no horizontal page overflow
  or broken images, selected links/buttons took focus. Not an accessibility
  audit or proof of deployment.

### Why the images fail the release check

Rechecked all seven [Pass 10 digests](#local-preview-artifacts), not a
fresh build. Both desktop variants paired with the server failed
`tools/check-release.py` as expected. Used `build/v2/platform/preview-SHA256SUMS`
and the [historical catalog export](https://github.com/LoricaOS/herald-repo/tree/e5fbad24aa3543b96bc0038a8e6a2b0d847dbab2)
for this negative check, **not** a staging service.

| Check | Result |
| --- | --- |
| Identity | All three x86 ISOs and their factory templates say LoricaOS `1.7.0`. Filenames are previews. Settings and `/etc/lorica-release` report Aegis `1.6.1`; the update marker and source pin say `1.6.0`. |
| Kernel | Live, update payload and both padded EFI slots agree on the Pass 10 local ELF (`fe3316ed…`), not the [published 1.6.0 pin](../tools/kernel.sha256). The template digests passed. Relabeling or rehashing the preview would not fix provenance. |
| Desktop | The 18 preview archives matched the local DB and all 74 owned files. **All 18 payload fingerprints differ** from the distribution lock. 16 retain the locked version; Applications and Diagnostics use 1.1.1. Both desktops deliberately omit the distribution meta-package. The 73 files from the baseline archives still match the public ISO. |
| Protocol | `python3 tools/desktop-cohort.py --check-protocol` found 18 named artifacts but failed: pinned Lumen uses a 6×12 menu, Shell 8×16. Setup's header differs as well. Don't repin just the shell. |
| Live service | `Release`, `Release.sig`, x86_64 and arm64 `Packages` at the [configured source](../rootfs/etc/herald/sources.list) returned HTTP 530. One network only. No evidence about which bytes are behind the error. |
| Historical tree | The signature verifies with the tree's own public point but **not** the OS anchor. That OS point occurs in the clients on both public and all three preview ISOs. Only the x86_64 index is present. Its hash and size match; 23/24 pool objects matched, Lantern was absent. No `loricaos-release`; desktop lacks Shell and Video. This is not a rollback copy. |

The offline release regression builds synthetic ISOs with ext2, FAT slots,
an install descriptor and a freshly signed disposable repository. It accepts
the matching pair and rejects wrong checksums, OS and kernel versions,
signature, index, pool bytes and a changed ISO payload even with updated
outer checksums. It runs in the x86 workflow, not as publication authority.
Also passed seven desktop package tests, two install-media tests and
`actionlint` locally. Hosted CI and clean full Linux builds were not run.

### Installed work and accessibility

`tools/test-installer.py --lifecycle --encrypted` passed on the Pass 10
server and dark desktop (`--desktop --session`). Both cancelled at final
review without writing either disk, installed to VirtIO and signed in on
two disk-only UEFI boots. Original unlock, changed login, saved document
and absence of live-only files passed. Desktop lock/resume passed twice.
Also followed the preview guide's one-disk server recipe with local EDK2,
headless QEMU and plaintext storage. `note` contained exactly `review\n`
after restart; `e2fsck -fn` passed. No physical or independent install.

Pass 00 had no formal accessibility score. Replayed the same keyboard
sequence on public 1.6.2 and both 1280×800 previews. Quick Terminal and
`pwd` worked on all three. `Alt+Space`, `calc`, Enter left the public
About window up; both previews opened Calculator, accepted Tab focus and
closed with Esc. On both previews `test-design.py --session --glass` and
`test-settings.py` (add `--light` for Light) passed retry, calculation,
lock/resume, Setup validation and cancellation, sign-out, all twelve
Settings pages, search, theme switch and reopen.

On the native greeter captures, sampled the two-pixel username focus edge
at `(148,366)` against the outer panel at `(147,366)` and the field at
`(150,366)`. WCAG sRGB contrast ratios were **9.01 / 9.42** dark and
**6.43 / 8.63** light. Sign-in button fill against the strongest text
pixel was **9.22** dark and **8.63** light. These are spot checks. The
public ISO bypassed the greeter. No claim for every wallpaper, complete
keyboard access, screen readers, low vision or full desktop scaling.

### Performance compared with Pass 00

Same Apple M3 Pro, macOS 27.0.1 arm64, QEMU 11.0.2 TCG, q35, `max`, two
vCPUs, 1536 MiB, standard VGA, VirtIO entropy and no network. Three rounds,
one live VM at a time. Medians below. Wall time begins before QEMU launch.
Ready means console login or all four desktop markers. Only the previews
include manual desktop sign-in with about one second of scripted keystrokes.
After two seconds settling, sampled host process CPU over five seconds and
final RSS, not guest resources. One public server RSS sample was unusually
low (28.4 MiB); the others were 149.1 and 151.4 MiB.

| Image | Bytes | Greeter | Ready | Host RSS | CPU, one core = 100% | Files |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Public server | 30,961,664 | — | 0.84 s | 149.1 MiB | 4.0% | — |
| Preview server | 83,296,256 | — | 7.15 s | 223.2 MiB | 4.2% | — |
| Public desktop | 45,707,264 | Auto | 1.32 s | 214.4 MiB | 9.0% | 0.20 s |
| Dark preview | 90,609,664 | 6.07 s | 7.42 s | 284.5 MiB | 8.0% | 0.14 s |
| Light preview | 90,617,856 | 6.35 s | 7.58 s | 284.8 MiB | 9.0% | 0.13 s |

Repeat with `python3 tools/measure-live.py MODE ISO` using `server`,
`autologin` (public desktop) or `desktop` (manual preview). Files measures
mouse-down to **both** connection and a changed central screen sample,
including the 120 ms click. This is an upper bound, not first paint or
the earlier 0.44 s scripted click. No speedup claim.

The [Pass 00 single samples](#first-measurement-not-a-performance-target)
were 0.98 / 1.45 s for public server / desktop and 7.92 / 6.97 s for
the early previews. The slower preview boot and roughly 70 MiB extra
host RSS relative to public media persist. The 18 uncompressed desktop
archives total 15,804,416 bytes versus 14,417,920 in the baseline. That
alone does not explain the ISO growth: the previews also carry separate
installation templates. Investigate boot and media size before release.

One timed plaintext `test-installer.py` run per preview took **24.84 s**
on server and **24.50 s** on dark desktop (`--desktop --session`), versus
the earlier 23.98 s observation. These include a 192 MiB disposable disk,
two boots, scripted input, offline checks and sign-in, plus lock/resume on
the new desktop. Neither an isolated copy benchmark nor a regression limit.

## Website · follow-up

The [website source and local build](website/README.md) supersede the
Pass 11 landing-page patch. The manual and catalog still use the
[remaining patch](v2-public-sites.patch). No deployment, OS image,
release pin or catalog change.

- The [refreshed tour and gallery](website/README.md#what-goes-where)
  show seven new 1280×800 captures from the Pass 10 v2 previews. The
  browser demo poster comes from the running 1024×768 1.6.2 guest;
  Getting Started shows a fresh 1.6.2 QEMU boot. Rechecked
  both application policy examples in the public ISO. ISO and checksum
  links match the release API and downloaded bytes. Ran both displayed
  checksum commands and compared QEMU arguments with the tested guide.
- The previous combined emulator also started an unrelated web UI,
  throwing a missing-button exception. The builder now checks both
  the original bundle and the extracted library. Clean online and
  offline builds agreed. The five distinct runtime assets total
  49,303,039 bytes; this isn't a measured network transfer size.
- Chromium 143 fetched no runtime files before Boot. Tested a blocked
  script, retry, cancellation, fullscreen, readiness of both panels,
  keyboard input in Quick Terminal, return to Stop, teardown and fresh
  boot. Both keyboard runs displayed `/home/live`. No uncaught exceptions.
- Checked Community, Try, Enterprise, the manual home and Getting Started
  at 14 widths from 320 to 1440 px. No horizontal page overflow. Axe 4.11.1
  reported no violations on those initial pages at 390 and 1440 px.
  Also checked menus, gallery focus return, all four Copy actions and
  the no-JS download path. Strict MkDocs build passed. This is not an
  accessibility certification or a physical touch-device test.
- The commercial domain timed out from this network. The local preview
  and mail link don't establish that the site or mailbox is operational.
  No outside reviewer or production rollout yet.
- After the screenshot refresh, rebuilt the sites with strict MkDocs.
  Checked all seven enlarged images and labels at 390, 768 and 1440 px,
  plus the demo poster → boot → stop path. The demo runtime and ISO
  remained byte-identical.

## 12 · Release convergence

**Rehearsal, not RC1.** [Build procedure](desktop-distribution.md#v2-rehearsal)
· [Machine-readable media and component checksums](v2-pass12-rehearsal.json)
· [Promotion checklist](release-review.md). Local files are under
`build/v2/converge/paired/` (`results/` for the ISOs, checksums and SDK,
`packages/` for the archives). No release tags, production signatures,
kernel edits, published lock changes or site updates.

| Final x86-64 rehearsal | Bytes | SHA-256 |
| --- | ---: | --- |
| Desktop | 86,188,032 | `0244f3efd13805277bf307806ad985ab6c3d82ed784d18b8e375c1197090cc4a` |
| Server | 52,992,000 | `12c80b8af0452a2eea21be20a433c33ecbefe3cfd3498df7bf7877b12572380a` |

### Inputs and boundaries

- LoricaOS `b302c30`, Glyph `93ba04d`, Lumen `68a1ff8`, Bastion `00920e6`,
  Dock `4df88bf`, Shell `da3baf5`, Applications `6d39832` and Diagnostics
  `6bb79a5`, **all with worktree edits**. Used the development Glyph tree,
  not the second unmodified checkout. `VERSION` is the intended 2.0.0
  version; the public OS release remains 1.6.2.
- Downloaded [16 exact app revisions](../tools/v2-apps.list) and checked
  archive hashes before replaying the 13 patches and SDK, packaging and CI
  changes. Online and offline staging agreed. Individually replayed the
  generated diffs from `build/v2/converge/handoffs/` on clean bases and
  compared the resulting trees. These are **not** changes in those upstream
  repositories. Don't apply the old pass patches on top of these diffs.
- Fresh Alpine x86-64 Linux 6.12.121 VM, QEMU TCG on macOS arm64, GCC
  14.2, GNU make 4.4.1. No network in the builder. Staged source archives,
  the checked coreutils, firmware, Limine and published Aegis **1.6.0**
  artifacts. Built musl 1.2.5, BearSSL 0.6, curl 8.5.0, TinySSH, FFmpeg
  6.1.2, OS C programs, Setup, recovery, both ESPs and both filesystems
  from scratch. No reused preview base, local kernel or test trust anchor.
  The keyless build omits the signed Herald demo fixture.
- **Not a clean distribution checkout.** Used Alpine's musl GCC/G++ instead
  of Bootlin for the C++ fixture. Rune 1.8.0 was cross-built separately
  with Rust 1.96.0 on macOS for `x86_64-unknown-linux-musl`; the new
  checksum-pinned, locked build script reproduced the exact non-PIE ELF.
  The Linux VM was populated in stages and reused build outputs for banner
  corrections. No hosted CI, ARM64 or physical-machine run in this pass.

### What passed

- One extracted Glyph 2.0.0 SDK for all 22 clients/components, no
  `GLYPH_VERSION` override. A second disposable image build produced
  identical manifests and file contents for all 18 defaults and `desktop`.
  SDK tarball hashes differed; no archive or ISO reproducibility claim.
  The desktop meta-package itself matched byte-for-byte across builders.
  All 23 archives including extras passed the 89-path check; only the
  default 74 paths and their package records were installed. The SDK
  sample built and passed its packaging check, not a new guest sample test.
- Protocol **2** rejects v1 at hello. The 2,504-byte menu layout is fixed
  in both directions. The SDK, Setup and all package declarations agreed
  on the header digest. Tested stale SDK replacement, header/pin mismatch,
  corrupt app and coreutils archives, missing rehearsal inputs, old menus
  and a tagged client with the wrong SDK. Glyph, Lumen, Bastion,
  Applications, Setup toolkit, Files, Editor, Network Manager and
  Minesweeper host checks passed.
- `tools/check-release.py` checked both live roots and both installation
  templates, package records, owners, payloads, kernel slots, updater,
  version markers and login banners. Verified 112 base entries in each
  live root, all 56 selected coreutils binaries and the Wi-Fi firmware.
  Earlier banner variants were rejected. The offline release regression
  covers signed-catalog and unsigned-rehearsal reports separately.
- `bash tools/ostest.sh` and `bash tools/servertest.sh` passed on the final
  ISOs. Both initially timed out with empty logs on the build host's PTY.
  Redirecting QEMU stdin from `/dev/null` let the unattended smoke tests
  capture serial output without changing the VM or success criteria.
- `tools/test-desktop.py --launcher --windows` and `--documents` passed:
  eight protocol-2 hellos in the first run, app search, menu actions,
  focus handoff, tiling, minimize/restore, file operations, sign-out and
  sign-in, drag and clipboard byte comparison. `tools/test-job-control.py`
  passed on the console, Terminal and Quick Terminal.
- `tools/test-installer.py --lifecycle` on **both** profiles (also
  `--desktop` for graphical Setup). Plaintext VirtIO installation, cancel
  without touching either disk, non-target disk intact, two disk-only
  UEFI boots with private EDK2 variables, changed login, exact saved
  document and absence of live-only files. `e2fsck -fn` passed twice per
  profile. No encrypted, interrupted-update or recovery qualification here.

### What still blocks promotion

`tools/desktop-cohort.py --check-protocol` rejected **18/18** published
tags. A real released Lumen 1.3.1 archive passed its old payload fingerprint
but failed the new SDK check. Distribution verification rejected the
rehearsal against all 18 published pins; no signed v2 catalog was provided.
Keep `tools/components.list` unchanged until the actual releases exist.
Review and release Glyph first, then rebuild the full client set and
publish the reviewed packages together. Use the **same archives** in the
distribution and catalog, not another build with the same version.

The published kernel passed the workflows above, not the complete
[signal](#02--foreground-jobs-and-terminal-resize) and [interrupted update](#03--desktop-distribution)
matrix. The older preview used an unpublished `fe3316ed…` ELF. A tag
named `v1.6.1` is not a published asset. Ask the kernel maintainers to
confirm the resize-signal and ext2 deletion-time behavior on their intended
release. Only pin published artifacts after review. Rebuild on clean
x86-64 Linux from the release lock, repeat the installed checks and verify
the staged signed catalog before considering promotion.

## 13 · Performance and footprint

**Local x86-64 rehearsal only.** The two new ISOs, `SHA256SUMS`,
`rehearsal.json` and test logs are in `build/v2/performance/result/`.
`build/v2/converge/paired/` remains the [Pass 12 reference](#12--release-convergence).
No change to Aegis, the package cohort, public sites, locks or catalog.

| ISO | Pass 12 bytes | Pass 13 bytes | Reduction | Pass 13 SHA-256 |
| --- | ---: | ---: | ---: | --- |
| Desktop | 86,188,032 | 42,500,096 | 50.7% | `825fe1523d0731cbaf798e5bbc6d58ccb9bbd37560c2d3af35a347cb60b1d057` |
| Server | 52,992,000 | 19,810,304 | 62.6% | `2a8429aa30592a8fc3d0d21e2a9d49e17584e640bfb1c053a508426e9f8e0366` |

### Where the savings came from

- The previous live roots contained 8,346,248 bytes of test executables,
  including 6,958,432 bytes for FFmpeg smoke and 1,063,376 for the C++
  fixture. The installer carried another copy. The [manifest](../rootfs.manifest)
  now assigns fixture files to `selftest`, `diagnostics`, `ffsmoke` or `soak`.
  Each has its own build target and filesystem. The packer omits associated
  capability files and Vigil services too, even when the binaries are cached.
  The normal server and desktop no longer build FFmpeg or the C++ fixture
  for the base OS. Building video packages from source still needs FFmpeg.
- The optical boot tree retained an unused 3,145,728-byte UEFI image next
  to the populated boot image. Removing it and separating test payloads
  brought the two ISOs to 65,724,416 and 32,528,384 bytes before compression.
- Kept `ramdisk0` directly bootable. An exploratory boot with both modules
  compressed took about 8.5 s, worse than the original desktop. Instead,
  [Setup](installation.md#source-and-commit-boundary) expands the private
  `LORINST2` factory snapshot on demand, before personalization or writes.
  The installer module fell from 42,492,416 to 10,606,080 bytes on desktop
  and 25,895,424 to 4,534,784 on server. The installed ESP is still an
  exact 8 MiB FAT volume. Only Setup links the pinned zlib 1.4 decoder;
  separating disk discovery reduced `lorica-update` from 50,856 to 18,088 bytes.
- Trimmed live root: 34,103,296 → 25,448,448 bytes on desktop and
  17,506,304 → 8,830,976 on server. **Logical sizes remain 48 and 44 MiB.**
  Live free space rose by 2,113 and 2,118 4 KiB blocks respectively.
  The 18 default desktop archives still total 15,974,400 bytes.

### Measurements against the exact Pass 12 images

Apple M3 Pro, macOS 27.0.1 arm64, QEMU 11.0.2 x86-64 TCG, `q35`, CPU
`max`, 2 vCPUs, 1536 MiB, standard VGA, VirtIO entropy, no network. Medians
of three launches per image, one guest at a time. Run
`python3 tools/measure-live.py autologin DESKTOP.iso --runs 3` and
`python3 tools/measure-live.py server SERVER.iso --runs 3`. Ready is wall
time from QEMU launch to all four desktop markers or console `login:`.
No manual sign-in. After two seconds settling, measure the **host QEMU
process** over five seconds, with one core equal to 100%. Neither guest
memory nor native CPU use. Files includes the scripted click, connection
and visible window change, not just process startup.

| Profile | Ready (range) | Host RSS | Idle CPU | Files |
| --- | ---: | ---: | ---: | ---: |
| Pass 12 desktop | 5.91 s (5.89–5.94) | 276.7 MiB | 10.4% | 0.14 s |
| Pass 13 desktop | 3.38 s (3.38–3.39) | 207.0 MiB | 6.2% | 0.14 s |
| Pass 12 server | 3.56 s (3.51–3.69) | 192.4 MiB | 4.8% | — |
| Pass 13 server | 1.64 s (1.63–1.65) | 142.8 MiB | 3.0% | — |

Separate serial timing runs put the median first `[SERIAL]` line at
5.296 → 2.787 s on desktop and 3.175 → 1.230 s on server. Most of the
improvement came **before** the first kernel message, not in Lumen.
Short CPU samples are noisy; no renderer, power or hardware claim.

**Install tradeoff.** Timed the last confirmation key to completion using
the [installer driver](../tools/test-installer.py) and a new 192 MiB plaintext
VirtIO disk each time. Order per profile: 12, 13, 13, 12. Desktop took
3.23 / 3.25 s before and 3.38 / 3.39 s after. Server took 2.75 / 2.75 s
before and 3.08 / 2.91 s after. Roughly **0.15 / 0.25 s more**, respectively;
only two trials per image and the serial check polls every 150 ms. This
includes verification, account setup, disk writing and growth, not just
decompression. All eight GPT and offline filesystem checks passed. Each
installed filesystem used 2,123 fewer 4 KiB blocks (8.29 MiB).

### Verification and limits

- Rechecked the old pair with its original verifier against
  `docs/v2-pass12-rehearsal.json`. Built the new pair in a networkless
  Alpine x86-64 VM using `make desktop-rehearsal server-iso` with the same
  SDK and package archives, published Aegis 1.6.0 and firmware. Reused the
  verified Rune binary and the staged Linux build between iterations, not
  a new Rust build or a clean distribution checkout. The new verifier
  checked both live roots, expanded templates, EFI slots and package
  ownership. All non-media fields of the two rehearsal reports match.
  Verified the boot hashes, exact expanded FAT images, 86 common manifest
  paths on live media and exclusion of 75 fixture, policy and service paths
  from both profiles and their templates.
- `ostest.sh`, `servertest.sh`, separate OVMF live boots, the capability
  ISO (18/18), `test-desktop.py --launcher --windows` and `--documents`
  passed. This includes sign-out/in, file operations and clipboard bytes.
  `test-installer.py --lifecycle` passed for plaintext desktop and server
  on VirtIO and server on 4K NVMe. Cancellation, non-target disk integrity,
  two disk-only UEFI boots, changed login and saved document checked.
  Encrypted desktop and server installed, unlocked and signed in from disk;
  not the second-boot encrypted lifecycle.
- A deliberately damaged snapshot digest on a separately built server
  test ISO was rejected by Setup; the disposable disk hash did not change.
  The C media reader passed both real snapshots and corruption, short
  read and framing cases with mocked I/O under UBSan. AddressSanitizer
  was unavailable here (even an empty startup probe timed out). Host
  media and release regressions, package tests, real ext2 factory anchors,
  suite isolation, auth, Vigil diagnostics, boot integrity, musl, crypto
  vectors and ext2 grow/repair passed.
- Dedicated diagnostics ISO: `migration-servertest.py` passed including
  the `400/400` spawn checks and a secondary account. The old driver
  could mistake editor echoes for output, sent literal backslashes in the
  heredoc and invoked a boot-gated probe that did nothing. The console
  now selects `--run`; unattended launch still requires the boot flag.
  With VirtIO entropy, the graphical soak reached its first 10-second
  heartbeat with five workers and zero reported errors, **not** a full
  600-second soak. H.264 (150 frames) and AAC clock checks passed on the
  separate FFmpeg fixture. Without entropy both test boots stalled before
  userland on this machine.

**Hold publication.** No hosted CI, physical hardware, ARM64, microVM,
signed v2 catalog, update interruption or recovery qualification here.
The [Pass 12 promotion blockers](#what-still-blocks-promotion) remain.
To roll back, use the intact Pass 12 pair and matching verifier. Do not mix
the old installer with new media or replace just one module in an ISO.

### Second Pass 13

**Local x86-64 rehearsal, not a distribution build.** Baseline:
`build/v2/performance/result/` above, checked with its original verifier,
its SHA-256 list and the Pass 12 package directory. The new pair,
`SHA256SUMS`, `rehearsal.json`, unsigned packages, guest logs and
measurement logs are separate in `build/v2/performance2/final/`. The
first pair and Pass 12 pair are unchanged. Roll back by booting the complete
first ISO with its own Setup; do not swap modules between generations.

| Profile | First bytes | Second bytes | Reduction | Second SHA-256 |
| --- | ---: | ---: | ---: | --- |
| Desktop | 42,500,096 | 33,878,016 | 20.3% | `18f736edb6de4f6070771798e192aa6a79b7339b627489f4b3b7e1c15a33cf2b` |
| Server | 19,810,304 | 17,690,624 | 10.7% | `36beb8e1e6f0151cd3af4bb1be7065b9e9daf8dab4e75dcde6361f58d809fd8f` |

#### What changed and why

- In a boot-only probe, adding 8 MiB to the second module moved first
  serial from 2.84–2.92 s to 3.40 s. A non-installable 512-byte placeholder
  reached it at 2.11 s. **Neither is a candidate.** Gzip level 1 on just
  the live root reduced the probe ISO to 27.45 MB but took 3.32 s to
  first serial and 3.79 s to both panels. Kept both modules and all boot
  hashes; kept the live root directly readable. A separate LZMA size
  probe saved bytes but would require another decoder and validation path.
- The x86 optical FAT volume now contains the two enrolled EFI loaders
  and occupies 1 MiB rather than 3 MiB. Both copies match the corresponding
  standalone EFI files. No change to the installed 8 MiB ESP, recovery
  path, or two kernel slots. These 2 MiB of optical savings are not a
  reduction in the bytes Limine must load as kernel modules.
- The 18 default desktop archives total 10,659,840 bytes instead of
  15,974,400. Six changed: Lumen, Bastion, both panels, Settings and Video.
  Lumen packs the native wallpaper as a 998,378-byte PNG instead of a
  4,096,008-byte XRGB file. All 1280×800 pixels match; decoding shifts
  work into Lumen startup. Bastion, Settings and Setup use the same PNG.
  FFmpeg's small build and section garbage collection reduce the stripped
  Video executable from 7,155,576 to 4,894,584 bytes with the same codec
  list. Rebuild FFmpeg in a **fresh** directory; an existing static archive
  is not rebuilt by the component packer. Replay the Settings and Video
  [handoffs](../tools/stage-v2-apps.py) with the matching component sources.
- Lumen delays the quick terminal, PTY and shell until first use. It polls
  client sockets together, waits for first damage before revealing a proxy,
  repaints the moving bounds including the landing frame and skips corner
  calculations in rectangular interiors. Both panels retry quickly at
  startup, then back off. The shell schedules its next tick at a second
  boundary and ignores invisible temperature changes when painting.
- Stored live roots: desktop 25,448,448 → 20,160,512 bytes, server
  8,830,976 → 8,839,168. Desktop gains 1,291 free 4 KiB blocks. The
  larger installer costs the server two blocks. Live capacity and inode
  counts are unchanged. The compressed factory modules shrink from
  10,606,080 → 9,368,064 and 4,534,784 → 4,504,576 bytes respectively.
- The main Setup cost was copying and checking the full logical root,
  not just inflating it. [LORINST3](installation.md#source-and-commit-boundary)
  stages 21 instead of 48 MiB on desktop and 10 instead of 44 MiB on
  server, plus the ESP. Only the private factory filesystem shrinks.
  Setup still verifies the whole snapshot before writing, reads back
  writes and grows ext2 on disk. Graphical progress coalesces intermediate
  updates within 50 ms. Encryption keeps the 100,000 PBKDF2 rounds and
  AES-256-XTS format, reuses the keyed HMAC states and lets BearSSL
  select AES-NI when supported or the constant-time software fallback.

#### Reproduction

Used a networkless Alpine x86-64 builder, the prior verified Rune binary,
the same Glyph SDK and unchanged published Aegis 1.6.0 and firmware bytes.
Rebuilt the affected components and ran `make desktop-rehearsal server-iso`
with `REHEARSAL_PACKAGES` pointing to the local cohort. Verified both
live roots, compact templates, package ownership, kernel slots and SDK
with `tools/check-release.py --rehearsal-packages`. No release lock,
signed catalog, public website or kernel changes.

Run from the OS root with the first and second directories intact. Stop
other guests first. The [comparison driver](../tools/measure-pair.py)
checks each ISO against its directory's sums, reverses order on alternate
trials, uses only new disposable disks, and calls the unmodified live and
Setup drivers. Separate phase probes avoid perturbing the live samples.

```sh
for test in live phases plain encrypted; do
    python3 tools/measure-pair.py build/v2/performance/result build/v2/performance2/final "$test"
done
```

#### Matched measurements

New measurements of **both** generations on the same M3 Pro and QEMU
11.0.2 TCG configuration as the first pass. The original 3.38 s desktop
number above was from a different run. Use the paired measurements here,
not the old table, to assess this change. Three runs per image, order
AB/BA/AB. Live readiness still requires console login or all four desktop
markers. The separate phase probe samples serial every 5 ms rather than
changing the standard driver's polling interval.

| Live metric (median) | First Pass 13 | Second Pass 13 |
| --- | ---: | ---: |
| Desktop ready | 3.22 s | 2.73 s |
| Desktop QEMU RSS | 207.0 MiB | 193.2 MiB |
| Desktop QEMU idle CPU | 12.6% | 11.7% |
| Visible Files launch | 0.13 s | 0.13 s |
| Server login | 1.63 s | 1.65 s |
| Server QEMU RSS | 142.6 MiB | 142.8 MiB |
| Server QEMU idle CPU | 6.8% | 7.2% |

The desktop was ready 0.49 s earlier (15.2%) with 13.8 MiB less host
RSS. The Files click still includes a 120 ms hold and a visible-pixel
check. **No measured server boot or memory win**: the 20 ms difference is
below one 150 ms polling interval. Server first serial was 1.218 vs
1.219 s. CPU is the host QEMU process, one core = 100%, over five seconds
after two seconds settling. The server samples ranged from 4.8–7.0%
before and 7.0–7.4% after. Don't extrapolate these small changes to
physical power use or guest CPU.

In separate phase probes median desktop first serial fell from **2.721 to
2.277 s**. From greeter to Lumen ready took longer (68 → 146 ms), consistent
with the extra PNG decode. Lumen ready to the last panel fell from 152 to
28 ms. Those intervals are medians of per-run differences. The last panel
was the shell in all six runs. The largest gain was in the firmware/loader
interval, not compositor startup.

For each desktop phase run, opened and dismissed Run ten times after the
desktop settled. Each cycle required connection and exit messages, visible
client pixels and exact background restoration in the sampled area.
QEMU CPU time per ten cycles fell from **3.08 s to 2.10 s** (median;
3.11/3.07/3.08 versus 2.00/2.10/2.82). This is work done, not elapsed
launch latency. The scripted key holds and observation delays are identical.

Also compiled both Lumen painters with the same `cc -O2`, first-pass
`tests/desktop.c`, Glyph sources and the same UI font. In ABBA order, three
100-frame batches per invocation, the median opening frame took
0.744 → 0.317 ms and drag took 0.613 → 0.255 ms. Both versions did
zero paints in 100,000 idle calls. This is a native synthetic 640×480
opaque client on a 1280×800 surface, not guest FPS. Raw measurements and
the local summary are in `final/bench/` (`results.json`).

For Setup, the interval is the final confirmation key through successful
completion, **not** time to first installed login. Each trial used a new
192 MiB VirtIO disk, with both GPT copies checked after shutdown. Two
trials per condition, order AB/BA; the 150 ms completion polling interval
limits precision. Plaintext trials also check ext2 and the installed
account offline. All plaintext trials grew to 46,843 blocks, with 2,230
used on server and 6,214 → 4,920 on desktop. The server's two extra live
blocks belong to Setup and do not carry through to installed usage.

| Final confirmation to completion | First Pass 13 (s) | Second Pass 13 (s) |
| --- | ---: | ---: |
| Desktop, plaintext | 3.37 / 3.41 | 1.65 / 1.64 |
| Server, plaintext | 2.91 / 2.92 | 1.35 / 1.35 |
| Desktop, encrypted | 26.97 / 26.47 | 3.07 / 3.05 |
| Server, encrypted | 23.25 / 23.31 | 2.29 / 2.27 |

The first pass's small plaintext install penalty is gone. The larger
encrypted gains depend on CPU support: QEMU `max` exposes AES instructions.
These numbers do not predict software-only disk performance. In a separate
server probe the encryption and readback phase alone had taken about
21 s; compact storage plus accelerated AES brought that below 1 s.

#### Checks and limits

- BIOS desktop and text smokes, OVMF live boots, the 18/18 capability
  suite and real ext2 anchor tests passed. Checked Limine hashes, both
  actual FAT snapshots, base inventory and fixture separation. A separately
  rebuilt server test image with a damaged inner digest was rejected by
  Setup and left the disposable target SHA-256 unchanged. The C reader
  passed both templates plus corruption, truncation, extra-sector and I/O
  failures under UBSan with mocked disk I/O. Host media, release, package,
  auth, crypto, ext2 grow/repair and Vigil tests passed.
- Both profiles installed, unlocked and signed in from disk with encryption.
  The standard plaintext lifecycle passed on desktop VirtIO and server
  4K NVMe, including cancellation, a second disk left intact, changed
  login, exact saved document, no live files and a second disk-only boot.
  The additional encrypted **server** lifecycle first failed because the
  test interrupted `sync`, not the following `sleep`, after five seconds.
  A separate run with at least 16 s before interrupting the shell witnesses
  passed the second unlock, changed login and persistence checks. That was
  not a pass of the unmodified five-second check or a timing sample.
  No encrypted desktop second-boot test.
- On the final desktop, launcher, menus, snap/restore, documents, sign-out
  and back in, clipboard bytes, twelve glass clients, and job control in
  both terminals and on the server console passed. On separate test copies
  without autologin: manual greeter, panel restart, settings, wallpaper
  picker, lock and pixel-identical resume passed. The synthetic media copy
  played 60/60 MPEG-4 frames with no drops, and captured both expected
  tones. The small FFmpeg build separately decoded 150 H.264 frames and
  passed the AAC clock test. The native Lumen tests also compare every
  decoded XRGB pixel against the source export. All seven dock icons
  passed the guest pixel check. A separate native comparison of clipped
  windows, both themes, legacy keys and glass matched all 120 first-pass
  framebuffer digests.
- **Extended filesystem check failed on both generations.** Adding
  `--settings --documents` to the desktop lifecycle completed the user
  workflows, but `e2fsck -fn` after the second boot returned 4 for the
  same two orphan records, inodes 317 and 319. Repeated on the new ISO;
  a read-only inspection found the expected document bytes and preferences,
  and both zero-link, zero-block inodes had `i_dtime = 1`. This matches
  the earlier deletion-time finding. No repair, local kernel substitution
  or waiver. Keep this distinct from the passing standard lifecycle.
- **Full graphical soak failed.** The original soak image had a missing
  dock despite its first clean heartbeat. A diagnostic build showed Vigil
  reading `/bin/citadel-doc` instead of `/bin/citadel-dock` at a page
  boundary. Looping over short reads and EINTR fixed it, including a mock
  regression with that exact split. On the rebuilt soak ISO both panels
  started, the clock region yielded 12 distinct hashes across 25 samples,
  and all 60 ten-second heartbeats arrived through 600 s. The last tally
  showed zero errors, but no `DONE` appeared within another 90 s. Only
  Calculator logged an app connection,
  and there were 47,707 `[VA] WARN: freelist full` messages. A 90 s
  baseline control also exhibited the allocator warnings and only one app
  connection. This does not establish a cause or a clean stress pass.
  The [soak driver](../tools/test-soak.py) checks the completion banner,
  app churn, panels, clock and warnings. Its checks were replayed on the
  retained serial and clock logs from the equivalent local QEMU run
  (`pc`, CPU `max`, TCG, four vCPUs, 2048 MiB, VirtIO entropy). See
  `final/checks/soak-report.json` and `final-soak/serial.log` under
  `build/v2/performance2/`.

No physical hardware, IA32 firmware boot, Secure Boot signing, ARM64,
microVM, hosted CI, interrupted updates or recovery qualification. The
Pass 12 promotion blockers still apply. No publication or kernel edits.

## 14.1 · Storage foundation

After the [Pass 13 reliability fixes](v2-pass13-reliability-fixes.md),
the [storage candidate and test record](v2-storage.md) cover multi-block
ext2 tables, large sparse files, administrative read-only disk mounts,
cache flushes and offline recovery. These checks use an unpublished kernel;
they do not qualify ext3, ext4 or physical removable media.

## 14.1B · Volume management

The [volume candidate and test record](v2-volumes.md) covers independent
GPT partitions, writable ext2 and FAT32 data mounts, device generations,
unmount and USB ejection, and the Disk Utility → Files → Editor workflow.
The client handoff is staged locally, not published in the package lock.

## 14.1C · Journaling and modern data volumes

The [journal candidate and test record](v2-journal.md) covers checksummed
ext3/ext4 transactions, recovery after interrupted writes, and exFAT data
volumes including positioned I/O above 4 GiB. The live desktop recovered
an independently generated ext4 transaction after explicit confirmation.
The boot root, Setup and recovery utilities remain on ext2.

## 14.1D · Experimental journaled root

The [system journal candidate](v2-journal-root.md) adds opt-in ext3 to
both installers, boot and offline recovery, including encrypted 4Kn media.
Ext2 remains the default. The same kernel expands native journal replay,
ext4 extent mutation and exFAT interoperability for secondary volumes.

## 14.1E · Disk Utility and storage qualification

The [combined candidate](v2-disk-utility.md) adds idle-volume checks,
explicit data-journal recovery, NVMe health, a restricted USB partition
editor and multiple simultaneous sticks. Aegis batches journal and 4Kn
writes, initializes ext4 allocation maps on demand and edits larger extent
trees and indexed directories. Ext4 remains data-only.

## 14.2 · Networking and connectivity

The [connectivity candidate](v2-connectivity.md) uses the 14.1E kernel
unchanged. Quick Controls, Settings, Network Manager, IPv4 Preferences and
the console now share a configuration workflow. DHCP, manual DNS and the
saved profile were checked on disposable installed desktop and server disks.
The two isolated adapter matrices both returned nonzero: VirtIO got a lease
but its first HTTP request timed out. A separate polling control passed.

## 14.2I · Aegis networking

The [link-aware candidate](v2-connectivity.md#142i-qualification) uses
`local-479b82fb33a1c90f` in both profiles. Aegis now preserves early TCP
handshake completion, retransmits the original SYN sequence, and provides
enough VMXNET3 packet starts for the measured bursts. Both isolated adapter
matrices passed without warnings. Live carrier changes reached the daemon,
console and four desktop views. Installed Manual settings survived cold
boot and cable cycles on ext2 server and ext3 desktop. AX200 disconnect
and association handling passed offline fixtures only. No release changes.

## 14.2J · Routing and persistence

[Development media](v2-connectivity.md#142j-qualification) use the same
`local-fb1eb28498837277` kernel in both editions. Two active DHCP leases,
metric changes, connected routes, DNS selection, routed clock sync and
six verified 2 MiB HTTP round trips passed on isolated virtual LANs.
The preferred adapter and the IPv4 editor selection changed independently.
One wireless station profile survives a randomized MAC. Encrypted password
storage and opt-in reconnect passed host fixtures, not physical radio tests.
Drivers, hardware qualification and release pins were left alone.

## 14.3 · Session controls

[Wave 1](v2-work-plan.md#wave-1) used the unchanged, unsigned
[14.2J pair and kernel](v2-connectivity.md#142j-qualification) in
`build/v2/routed/candidate/`. All three SHA-256 entries matched. QEMU
11.0.2, x86-64 `q35`, two vCPUs, 1536 MiB, no network. See the
[commands and source traces](v2-sessions.md) for reproduction.

| Observation | Actual result |
| --- | --- |
| Live server · 14.3A1 | Two original trials lost the seventh prompt after `exit` and `exit 0`. The [new regression](../tools/test-console-logins.py) passed `--exits 0` and `--exits 2` (one and three usable logins). The default run returned nonzero at login 7 after six `exit 0` commands and 15 s without a new prompt. `getty` restarts rose from 0 to 5 with no last failure. **Not fixed.** |
| Live desktop | Seven same-account sign-outs and returns to Bastion, Lumen and both panels; Calculator connected afterwards. This was a separate control, not installed multi-user testing. |
| Live job control | [Console, Quick Terminal and Terminal](../tools/test-job-control.py) passed foreground interruption, pipeline status, identity and working-directory checks on the live user. |
| Live documents · 14.3C1/E1 control | `test-desktop.py --documents` passed Files → Editor → Terminal, overwrite cancellation, unsaved review, re-entry, drag and clipboard byte comparison. The log distinguished Editor launches by Files and Lumen. It did not prove final reaping or draft recovery. |
| Installed server · 14.3B1 | [Disposable ext2 installation](v2-sessions.md#installed-accounts), two disk-only UEFI boots. `river` (0:0) and `reed` (1000:1000) each signed in on both boots. `whoami`, `pwd`, home, `Pictures` and marker owners matched. Each `session.txt` contained its own `<user>-note` plus newline after cold boot. `e2fsck -fn` passed on all three stopped-disk copies. |

The first fixture run rejected an interleaved successful ext2 flush message.
The parser now ignores only that complete diagnostic, not arbitrary extra
output or sync errors. Its host check and the repeated guest workflow passed.
The firmware pair was QEMU's `edk2-x86_64-code.fd` and `edk2-i386-vars.fd`.
The harness stopped QEMU between boots; this is **not** guest shutdown evidence.

**Source and host checks.** The [ancestry and application maps](v2-sessions.md#process-ownership)
distinguish parentage, window lifetime and reaping. Aegis's existing
`test/process_lifecycle_test.py`, Vigil launch and diagnostics fixtures, and
the four soak-checker tests passed. Staged Files tree, Editor model and
Calendar date/conflict tests passed. In Glyph 2.0,
`make test-documents TEST_SANITIZERS=undefined` passed; the default AddressSanitizer build
did not complete its run on this host, and a minimal sanitized executable
also timed out. No default-sanitizer pass is claimed.

Wave 1 stopped at tests and proposals. No runtime, image or release
changes were made in that wave.

## 14.3 Wave 2

**Local x86-64 qualification, not a release.** The unchanged 14.2J server
again lost prompt seven. On the installed 14.2J desktop the second login
failed to bind `/run/lumen.sock` (`EACCES`), despite a Lumen ready marker.
The [new regression](../tools/test-desktop-accounts.py) checks for that
failure and requires a fresh listener and both panels.

Built in separate copies of the routed development roots. Recompiled
Vigil, login, stsh and sh with the local musl toolchain. Rebuilt the Glyph
2.0.0 SDK, then Lumen and Bastion against it. Validated their two unsigned
packages (13 owned files) and refreshed the development Herald database.
Used the existing firmware, ESPs, kernel and remaining app payloads; rebuilt
the ext2 roots and install media with the OS ISO rule. This is **not** a
clean Linux rebuild or a new kernel pin. Same QEMU configuration and UEFI
pair as Wave 1. [Commands](v2-sessions.md#graphical-account-switching).

| `build/v2/sessions/` input or output | SHA-256 |
| --- | --- |
| `candidate/server.iso` | `e941518a4d9e7f21c66b74c243d1731a98788b558af80494a203d5dd77f3f656` |
| `candidate/desktop.iso` | `835bd7968ca10d2e722dfcc0ce432de0840d501ba211e0b34d49e985e5cab595` |
| `candidate/aegis-stripped.elf` (unchanged) | `fb1eb2849883727796c569f20d651622e170613a53d6195a394588fff4ea7a8d` |
| `sdk/dist/glyph-2.0.0.tar.gz` | `33ca9660ababe856d9928e2620da1272d40e6f6c0182445f6b88e637af282953` |
| `final-pkgs/lumen/lumen.hpkg` | `bab82113636102cdc5c73679600e2f80a009176861f0a910b67473ec1091a6c6` |
| `final-pkgs/bastion/bastion.hpkg` | `2fe83a998252dc3fa25c3c0ea91725a07a6940e38863764120d4bcc472155c70` |

| Workflow | Observed result |
| --- | --- |
| A2 · Live server | `test-console-logins.py` and `--failed-command` each completed 12 exits and **13 usable logins**. Restarts 0–12, last failure `-` throughout. `vigictl restart getty` also returned to a working login, followed by normal logout and re-entry. |
| A2 · Negative control | Separate `missing-final/server.iso` without `/bin/login`: six status-127 startup errors, no seventh attempt for four seconds, guest still running. The host fixture also verifies the `Exhausted` state. With stsh omitted on an earlier development build, the fallback shell reached seven logins after six `exit 1` commands. |
| B1 · Installed server | Two disk-only boots. Both accounts' identities, home directories, ownership and distinct `session.txt` contents matched. Three offline filesystem checks passed. |
| B2 · Installed desktop | `river → reed → river` in one disk-only boot. Three fresh listeners, desktops and panel pairs. Terminal identity and cwd, distinct files, empty initial paste plus positive copy/paste, theme and wallpaper restoration all matched. `reed` also locked/unlocked and reconnected Disk Utility after authorization, with no disk action. Exact files, owners and preferences verified offline. Two offline filesystem checks passed. |
| Live desktop | Seven sign-outs and re-entries, Calculator, lock/resume, manual Bastion restart from Quick Terminal, new greeter, login and Calculator. One autologin, nine Lumen starts. `test-desktop.py --documents` and live job control on all three terminal surfaces passed. |
| Manual desktop control | `manual-final/desktop.iso` (autologin omitted), `test-desktop.py --session`: interactive retry, pointer submit, both panel restarts, tiles, lock/retry with identical resumed client pixels, cancellation, sign-out and re-entry passed. |
| E2 · Library probes | Separate test-only server images, not the regular pair. `draft-final/server.iso`: three generations up to 512 KiB, discovery and discard. `draft-installed/server.iso`: SDK-linked probe wrote three generations per account, cold booted, recovered and discarded each user's latest text, and confirmed the two original notes were unchanged. These were synced checkpoints, not power cuts. |

**Host checks.** Vigil launch and diagnostics, stsh host tests, login and
installer migration, desktop packages, soak checker, both account evidence
fixtures, Lumen, Bastion and the full Glyph test suite passed (UBSan for
Glyph, not default ASan). [Nine contract examples](../tools/test-app-lifecycle.py)
exercise C2/D1 using synthetic results. No application registry or crash UI
was added. A4 is a [recommendation](v2-sessions.md#survivor-policy), not
teardown enforcement.

**Limits and rollback.** No claim of arbitrary descendant cleanup, full
account isolation, third-party shell readiness, Editor or Calendar recovery,
power-loss safety, endurance, ARM64 or hardware qualification. Use the
unchanged `build/v2/routed/candidate/` pair for comparison or rollback.
Keep the matching Vigil, session programs, Lumen, Bastion and policies
together; do not transplant just one package. No release inputs changed.

## 14.3 Wave 3

**Local development only.** [A4 approved](v2-sessions.md#survivor-policy);
A5 remains open. On `paired/desktop.iso` a Quick Terminal `stsh -c`
job slept for 12 seconds and then wrote `oldjob`. The next greeter
appeared at 1.78 s and the new desktop at 3.02 s. The marker was readable
after re-entry despite a shell reap and a direct-child drain. Do not
equate those observations with ending the session tree.

Compared [Wave 2](#143-wave-2) and 14.2J checksums before and after.
Used separate `build/v2/wave3/` roots, existing ESPs, firmware and the
same local Aegis binary. Rebuilt Vigil and stsh, the development Glyph
SDK, Lumen, Bastion and four clients. Replayed the full [16-source series](../tools/stage-v2-apps.py)
offline, checked that all eleven changed client files reproduced exactly,
and verified all six unsigned packages against their manifests, Herald
database hashes, 26 owned files and the assembled payloads. Reused the
other Wave 2 components. No change to the Glyph window wire layout,
kernel, capability grants, release pins or published artifacts. Keep
the new Bastion/Lumen private messages and the PTY shell convention
together. Not a clean Linux rebuild.

| `build/v2/wave3/` | SHA-256 |
| --- | --- |
| `candidate/server.iso` | `f2c466fb531039894b8dcfd5f0c8a58dfef5248cc0998d57b6bbb8c1564b5f4b` |
| `candidate/desktop.iso` | `ffaa4b74971ab3e06e4f87657b5a4d20e4af607cd97671654d8bad6e0eeb6137` |
| `candidate/aegis-stripped.elf` | `fb1eb2849883727796c569f20d651622e170613a53d6195a394588fff4ea7a8d` |
| `sdk3/dist/glyph-2.0.0.tar.gz` | `6018a5a14a4bc8506d70bf4a08e9f26661a759624825998e2e7a642a95034f31` |
| `stage-pkgs/lumen/lumen.hpkg` | `7db2894f9d036846af32c7a4bbffbfae8848b20dd43abed94a72c8eafebaca7f` |
| `stage-pkgs/bastion/bastion.hpkg` | `e72a9b2c402168c2956502ade3a91c1791ab81e05ee27121f400c01d75c74fca` |
| `stage-pkgs/lumen-editor/lumen-editor.hpkg` | `fa180a50c41d975da5da0386f83e8cbb65caa44f69fc8c3eac0511c422ea5387` |
| `stage-pkgs/lumen-calendar/lumen-calendar.hpkg` | `d63ce4154a2404074b36ef99899c67a54a282cddb6e5a11eef68c1bfd1611c48` |
| `stage-pkgs/lumen-filemanager/lumen-filemanager.hpkg` | `e6882b5531810cbf4f3481ed4a5f670e021ecaf768a714ea5d182653955f06c4` |
| `stage-pkgs/lumen-terminal/lumen-terminal.hpkg` | `bbb12aa50814a55dc78d6f12922ecea43059e625b1867e7e97c46ceac2604777` |
| `paired/desktop.iso` (before unresolved-job reporting) | `26ef49301b9d74192508ce0626032b9d4f0b252b189e9feafcb0bb293a641d0c` |
| `broken/server.iso` (missing login) | `784653bb1dd2c73d0aa79c93f75d7cac2a60651550067326615842d57f762321` |
| `no-display/desktop.iso` (zero-exit stub) | `6feeccc006fc3ed167b7fa36f3fd16efef98a012d0ff2a57d45a09c49b8bdf1c` |
| `manual/desktop.iso` (no autologin) | `8d840bc76d34dc0763c253754b7ad65d680404beec3281fe3d2aa2f735351de9` |
| `trace/desktop.iso` (test-only PID 1 wait trace) | `b73b8559c3aa5fd47f45f7526eeaecdfecec8e79d8da6de99c0aca3dfa91dd72` |
| `app-final/desktop.iso` (app failure fixtures) | `b4a0014e9f3d440f211365d188317c81c8df830c7aeeadabe5feb7a09f4a8f2a` |

**Controls and host checks.** The Wave 2 live server treated heredoc
body lines as commands. The [new lexer path](../user/bin/stsh/lexer.c)
waits for the closing delimiters. 28 stsh host cases, Vigil launch and
diagnostics, mock auth migration, both account evidence fixtures, app
contract and wait evidence tests, desktop package and soak checks passed.
Lumen tests exercised real rendering, clean and repeated failed waits,
dismiss versus clear, and ID exhaustion. Bastion host children tested
startup timeout, early zero exit, invalid requests, lock failure, one
unlock and sign-out. Glyph's full suite passed with UBSan, not ASan.
The replayed Editor, Calendar and Files `make check` targets passed.

**Failure budget.** Missing login: six failed launches, then ten seconds
with no seventh attempt. Replacing `/bin/lumen` with the guest's `true`
in a separate root: six failures despite zero exits, only the first launch
autologged in, no false desktop readiness and no seventh greeter within
11 seconds. The supervisor's fake-clock test checks the 1/2/4/8/8-second
minimum schedule, a 60-second stable daemon reset, failed forks, shutdown
and the difference between session turnover and elapsed time.

**Installed identities and jobs.** [GNU make session-test](v2-sessions.md#graphical-account-switching)
on the candidate pair, QEMU `q35`, two vCPUs, 1536 MiB, no NIC, UEFI
firmware copies for disk boots. Both live console variants reached
13 usable logins. The installed server cold-booted both accounts, and
the desktop completed `river → reed → river` with per-user documents,
preferences, clipboard checks, Disk Utility reconnect and secondary unlock.
Seven live sign-outs plus a manual greeter restart also passed.
The guest observations below are examples, not expected PID constants.

| Account | Console shell → fresh child | Terminal shell → fresh child | Quick Terminal shell → fresh child |
| --- | --- | --- | --- |
| `river` | 4 → 13 | 16 → 28 | 47 → 49 |
| `reed` | 33 → 39 | 74 → 84 | 103 → 105 |

The console shell matched the supervised getty PID. Fresh interpreters
and both graphical shells reported baseline capabilities; both same-process
login shells also reported the three expected login grants. `whoami`,
`pwd`, redirected pipeline, literal heredoc, background completion, two
foreground interrupts and the status file matched on all six surfaces.
These are [userland observations](v2-sessions.md#installed-jobs-and-identity),
not proof about every hidden kernel flag or descendant.

**Draft recovery.** The complete `gmake session-test` run exited 0,
including a separate [cold installation](../tools/test-draft-recovery.py).
Stopped QEMU after guest sync with both windows dirty and newer input
not checkpointed. Both external originals matched offline. On the next
boot `reed` saw no offer; `river` deferred, reopened and restored both.
After an unsuccessful Save As, Editor wrote exactly `onetwo` to a new
file, leaving `external` plus newline at the original. Calendar's first
conflict review was cancelled. Confirming the next one retained `newer`
on the first date and recovered only `next` on the following date.
Explicit discard and clean reopen passed for both clients. All eight
offline `e2fsck -fn` checks across the three installations passed. No
guest shutdown or mid-write power cut is implied.

**Launches and waits.** [`test-session-lifetime.py`](../tools/test-session-lifetime.py)
on the candidate observed the following on one boot. Lumen collected
Files (13), Terminal (17) and Calculator (19), each after exactly one
first frame. Files reaped Terminal (14) before exiting. Files' Editor
(16) continued to edit and save after its parent exited. Both Terminal
processes collected their shells, and Lumen collected the Quick Terminal
shell. The test also required the direct-child drain before the greeter.
On the separate `trace/desktop.iso`, `--trace-adoption` matched Files'
Editor PID 16 to **exactly one PID 1 wait** after Files exited. Neither
Lumen nor Files claimed that wait. The uninstrumented Vigil rebuilt
from the same source matched the candidate binary byte for byte.

The separate `test-desktop.py --documents` workflow on the candidate passed
copy, rename, overwrite cancellation, unsaved review, working directory,
sign-out/re-entry, reopening, drop and clipboard byte comparison. In this
child-first control Files collected Editor twice and Terminal once before
exiting; the new desktop's Files also collected its opener.

**Known policy failure.** `--unfinished` on the **candidate** confirmed
the changed behavior: a Quick Terminal shell reported unresolved work,
Lumen withheld clean sign-out, Bastion failed and Vigil started a manual
greeter. After signing in again as the same live user, the marker went
from absent to `finished`. This reproduces a survivor; it does **not**
show cross-user file access. The application wait ledger is not a
replacement for kernel-backed lifetime ownership. No extra signaling
grants or UID/group sweeps were used.

**Failure UI.** The [isolated app probe](v2-app-lifecycle.md#disposable-controls)
created two identically titled windows after delaying the first paint.
Observed one first frame and one clean wait. The Calculator substitute
exited 1 twice before connecting. The captured Error Viewer showed one
`App · calculator: exit 1` row and then two after dismiss/relaunch, not
a duplicate for a single wait. Ctrl+L returned to the clean desktop.
Missing Editor produced a local Files error (ENOENT) without a child.
Neither failure created a Vigil error or a serial copy of the app event.

**Manual desktop.** `test-desktop.py --session` on `manual/desktop.iso`
passed the manual retry,
pointer submission, both panel restarts, menu and tile actions, lock
retry, pixel-identical client resume, default cancellation, explicit
sign-out and fresh Calculator launch. The host pipe test also closes
the child request pipe during a lock prompt and checks that even an
otherwise successful prompt cannot send `U` afterwards.

**Rollback and exclusions.** Use `build/v2/sessions/candidate/` as one
matched pair. Never deploy the deliberately broken or instrumented images.
No arbitrary descendant termination, full account isolation, automatic
draft retention, power-loss guarantee, Monitor app-event import, endurance,
ARM64, physical hardware or release qualification.

## 14.3 Login scopes

**14.3A5 · Local, unsigned, not a release.** Implemented the approved
[survivor policy](v2-sessions.md#survivor-policy) in Aegis and LoricaOS. Preserved
the [Wave 3](#143-wave-3) desktop, server and kernel checksums. Rebuilt
its kernel byte-for-byte before modifying Aegis. Reproduced the delayed
write after re-entry on those control bytes. The old reproducer is now
`--wave3-survivor`; `--unfinished` **requires cancellation**.

**Inputs.** Worktree bases plus local changes: Aegis `92393b6ebc5c`,
LoricaOS `b302c30e5cef`, Lumen `68a1ff80642e`, Bastion `00920e624d4b`.
Built Aegis separately (`build/pass143/final`, existing full config,
`gmake dist`). Used `LOCAL_KERNEL` and `LOCAL_KERNEL_SHA256` with the
verified stripped ELF. Copied the Wave 3 roots to `build/v2/lifetimes/`,
rebuilt Vigil, built both unsigned display packages against the existing
Wave 3 SDK, updated Herald records and rebuilt both live and install
images. macOS arm64 cross-build, `mformat` for FAT16, not a clean Linux
distribution build. No grants, release pins or Glyph wire layout changed.

| `build/v2/lifetimes/` | SHA-256 |
| --- | --- |
| `handoff/desktop.iso` | `ef598e17034d34f394f6d1b4acd51c32ca317c3775e2f581c3b9e264207c71d0` |
| `handoff/server.iso` | `e3db18e0d18153b481a387c18e3a5ee75678fc9e794345216468069de4990b76` |
| `handoff/aegis-stripped.elf` | `c5639f3ae6eb9a31f82c3225630f87d4b11b1879dfbe731db6978b7ae00f90f4` |
| `handoff-pkgs/lumen/lumen.hpkg` | `4b20339b8eb0ded33c994167da2d643720f3dff7d810828e60a181a4d11a888c` |
| `handoff-pkgs/bastion/bastion.hpkg` | `6d41d5db7c3029fb2ba082a94abecab9606d51effe5186b0a872bc575182bd18` |
| `candidate/desktop.iso` (prior listener order, negative control) | `ad96379852443ca62f07cc40d356762fcb8b69004e86484c27d4dffc79f981e9` |
| `handoff-lock/desktop.iso` (lock loss) | `440bd9541c48672710476ecc29b4a74b0c55af0ea42eecb58e2e2d23e98c427a` |
| `early/desktop.iso` (zero-exit Lumen stub) | `a8233c207ba4fbeaf61e74e8cb61eab432afea84d1e8c0a887a303387f933143` |
| `handoff-adopt/desktop.iso` (detachment and PID 1 wait trace) | `1adc4b73c1247089fa3d6cde8676e784a67bb89187a3938d75f1b21f7dd537d8` |
| `abi-control/server.iso` (Wave 3 kernel) | `9d01463e0281930b48f741e48446a1af7cc466125e05f22ee3a76dbe36b9b639` |

**Media checks.** Extracted each `handoff` ISO. Verified the boot ELF,
both padded ESP slots, the installation module digest and both rootfs copies of the
update ELF, `local-c5639f3ae6eb9a31` labels and Vigil. Checked all 13
owned Lumen/Bastion files and package hashes on the desktop live and
factory roots. `e2fsck -fn` passed on all four extracted filesystems.
These are targeted checks, not a passing `check-release.py` pin gate.

**Kernel.** Aegis `gmake test` and `gmake -f Makefile.arm64 test` passed
in QEMU: 46 guest checks per architecture, including the required `login
scope adoption, escalation and isolation` marker, plus the boot smoke tests.
Checked independent authority, fork, vfork, exec, new-session spawn, a
worker thread, adoption, post-TERM refusal of new work, KILL wait statuses
and a zero count. A simultaneous same-UID login and ordinary unscoped
child both returned their expected status afterwards. Host scheduler
fixtures covered stopped members, publication after a racing stop, rejected
selectors, missing authority and zombies. Process, memory, FD, stack and
captest evidence checks passed. Capability and terminal authority fixtures
passed with UBSan only; the default ASan/UBSan host runs timed out.

**Listener regression.** `candidate/desktop.iso` cancelled the foreground
Terminal job, but the dock reconnected while Lumen was waiting and got
EOF instead of a hello reply. Vigil reported `citadel-dock: exited with
status 1` and restarted it. The new `--foreground` check reproduced the
failure. `handoff` closes the listener before disconnecting clients; only
the desktop package, its record and dependent media changed. The server
and kernel are byte-identical. The foreground and background checks
both passed on `handoff`, with no late writes or panel restarts. Seven
live sign-outs and a manual Bastion restart produced eight ordered scope
drains and no broken panel handshakes. Use `handoff`, not `candidate`.

**Matched guests.** [GNU make `login-scope-test`](v2-sessions.md#kernel-login-scopes)
passed on `handoff`, including the foreground check (QEMU x86-64 `q35`,
two vCPUs, 1536 MiB, no NIC). Console, Terminal and Quick Terminal jobs
acknowledged startup and left no late marker. The desktop cancelled
sign-out and locked and resumed before confirmation. The panel PIDs and
restart counts, and the server's DHCP and SSH rows, were unchanged.
Files collected Terminal, then exited before Editor, which could still
save. On a disposable UEFI installation, `river → reed → river` drained
two distinct generations. Both home directories contained the right
owner's `armed` marker and neither contained `oldjob`. Terminal and
Quick Terminal job evidence, clipboard and preferences also passed.

**Adoption control.** On `handoff-adopt`, the test app double-forked through
`setsid` and exec. PID 15 confirmed membership **after** adoption. Lumen
reported a clean direct drain and Bastion ended normally. The helper then
acknowledged TERM, died by signal 9 and had exactly one PID 1 wait, all
before generation 1 drained and a new greeter appeared. On a separate
boot PID 1 collected Files' orphaned Editor exactly once after it saved.
The trace and helper are absent from `handoff`. The fixture runs as an
app and keeps its inherited diagnostic descriptor. An earlier PTY-based
probe did not produce an adoption marker and was not counted.

**Regression checks.** Vigil host tests exercised a delayed last reap,
rejected launch, timeout, operation failure, manual restart and status
publication. Lumen and Bastion host suites passed, including a stalled
`D` handoff with a still-live child. The separate `handoff` UEFI draft
run passed interruption, cold boot, other-user exclusion, Later, Restore,
failed save, conflict, discard and exact-byte comparisons for Editor
and Calendar. `test-desktop.py --documents` passed when run separately:
the guest stopped for unsaved review before teardown and passed
sign-out/re-entry, reopening, drag and clipboard comparison.

**Timing failures.** The first pair's `session-test` sent SIGINT to
`stsh` instead of the expected `sleep` on return to `river`. An overlapping
`--documents` run on `handoff` interrupted `cat` and `stsh`; a serial
`session-test` run interrupted `/bin/test` on the installed server. None
of those runs passed. The [shared helper](../tools/job_control.py) now
allows at least 2.5 seconds for compound commands before sending Ctrl+C,
preserves longer encrypted-disk delays and only accepts a fresh `sleep`
SIGINT after that input. This is still a timed witness, not a readiness
protocol.

**Serial rerun.** On the unchanged `handoff` pair, the complete
`gmake session-test` exited 0 after the harness adjustment. Both live
console variants reached 13 usable logins. Two installed console users,
seven live desktop sign-outs plus manual restart, `river → reed → river`
with job and account checks, and the cold two-client draft workflow
passed. All eight offline filesystem checks passed. `gmake login-scope-test`
also exited 0 on a separate rerun with the new interrupt checks. See
`final-session-test.log` and `final-login-scope-test.log` under
`build/v2/lifetimes/checks/`.

**Failure controls.** On `early`, the zero-exit stub exhausted the five
retries: six distinct generations drained, one boot autologin, no false
desktop and no seventh launch in 11 seconds. On `handoff-lock`, Lumen
called `_exit(97)` during lock. Bastion reported failure. The delayed
shell and sleep died. Vigil drained the scope and recorded one service
error before a successful manual login. No late write or panel replacement.
On `abi-control`, six scoped launches failed with `ENOSYS`, with no fallback login prompt
or seventh attempt in 11 seconds.
Never distribute a deliberately broken or instrumented control.

**Reproduction.** Run the [matched-pair checks](v2-sessions.md#kernel-login-scopes)
first. Run the timing-sensitive guests one at a time. These four
additional images are test-only; the desktop controls use live autologin.

```sh
w=build/v2/lifetimes
python3 -B tools/test-session-lifetime.py "$w/handoff-adopt/desktop.iso" --detached
python3 -B tools/test-session-lifetime.py "$w/handoff-adopt/desktop.iso" --trace-adoption
python3 -B tools/test-session-lifetime.py "$w/handoff-lock/desktop.iso" --display-loss
python3 -B tools/test-session-lifetime.py "$w/early/desktop.iso" --broken-display
python3 -B tools/test-session-lifetime.py "$w/abi-control/server.iso" --no-abi
```

**Rollback.** Revert to the whole Wave 3 pair for comparison only; it
has the known survivor. Do not boot a new Vigil on a previous kernel
expecting interactive access. No release, ARM64 OS media, hardware,
remote session, shutdown, endurance or full account-isolation sign-off.

## 14.3 Desktop recovery and endurance

**14.3D4 / G1 · Unsigned development only.** Local worktree bases plus
changes: LoricaOS `b302c30e5cef`, citadel-dock `4df88bf5c078`. Aegis
`92393b6ebc5c` with the [existing login-scope changes](#143-login-scopes)
was reviewed, **not modified or rebuilt**. On this macOS arm64 host the
guests ran one at a time in x86-64 QEMU 11.0.2, q35, two vCPUs, 1536 MiB,
std VGA, no NIC. Installed checks used a private 192 MiB VirtIO disk,
plaintext ext2 and copies of QEMU's `edk2-x86_64-code.fd` and
`edk2-i386-vars.fd`. No hardware, guest shutdown or release qualification.

**Inputs.** Under `build/v2/recovery/`, `control/` copies `lifetimes/handoff/`
from the previous pass. `fixed/` changes the dock package and its Herald
record, then regenerates the desktop media. The server and kernel are
byte-identical to the control. `trace/` is a separate diagnostic pair:
unmodified handoff roots **without** the new dock and `proc_trace` added
to disposable live and installed boot configs before enrollment. Use
`fixed/` for development, not the fault/trace controls.

| File | SHA-256 |
| --- | --- |
| `fixed/desktop.iso` | `3a552b907e10a7bbe30d96cb7b350fe459592f017c1565911b8368a86758437e` |
| `fixed/server.iso` | `e3db18e0d18153b481a387c18e3a5ee75678fc9e794345216468069de4990b76` |
| `fixed/aegis-stripped.elf` | `c5639f3ae6eb9a31f82c3225630f87d4b11b1879dfbe731db6978b7ae00f90f4` |
| `dock/citadel-dock.hpkg` | `2edff90d39fac3b0bf795e1ad8972093be87924cf5df7de5b9abdef8cea4b833` |
| `trace/desktop.iso` | `392a8307416901cd25c70a8c529f6f7f6c0f594047fb84f7d9e1b8580ecb3a36` |
| `trace/server.iso` | `375548edb7929398566832d21902a993e395f9588357f72ccfeb6881fe26973e` |
| `probe/desktop.iso` (old dock, negative) | `ed063477949de6c02725eb4a7538fd416d95c4979d59a2db5c12fe9a3f479686` |

**Regression.** The first Lumen opened its listener, presented the first
composite and exited **before** sending `R`. Both clients saw EOF reading
the hello reply. On the old dock this caused `lumen_connect=-5 (giving up)`
and `citadel-dock: exited with status 1`. Vigil re-executed the dock.
The compositor's normal close ordering cannot help after `_exit`.
The dock now retries a failed hello (`EIO`) once on a new socket.
`ECONNREFUSED` resumes its usual greeter wait; persistent I/O failure or
protocol mismatch still exits. No changes to the wire, panel policies,
authority, kernel or normal Lumen binary. `checks/pilot.log` is a
negative control, not a pass merely because a later desktop worked.

**Recovery fixtures.** Follow the [build and guest commands](v2-sessions.md#desktop-failure-recovery).
The initial replay counted an adopted startup sound process as a second
greeter exit. Both had `/bin/bastion` as their image. Matching the actual
supervised PID instead of a basename disambiguated them. A host fixture
requires the right exit even when the helper races the greeter.
The ordinary panel-control run also passed on the preserved desktop copy:
one Files lifetime across four changes, separate shell and dock TERM
observations in use and while locked, working dock focus and Files menu
actions after each, two complete sign-outs and a working manual login.

**Media controls.** Checked the six dock payload files, SDK metadata,
package hash, extracted desktop boot module hashes, update ELF, installer
digest and ESP, offline filesystem and exclusion of autologin from the
template. `gmake session-probe-media` compares each original binary before
wrapping. The three disposable roots passed `e2fsck -fn`. Extraction
confirmed the same kernel and raw ESP, process tracing, module hashes and
the intended substitutions only among Lumen, Vigil and the panels. A
stale dock source, wrong input ISO and corrupted dock probe were each
rejected. An interrupted build must not reuse the previous manifest.
`build/session-probes/SHA256SUMS` pairs the input with three separate
ISOs. Their filesystem timestamps can change on rebuild. On both `fixed`
and `trace`, verified the two ESP slots, live and installed command lines,
update ELF and offline `e2fsck` for each factory filesystem. No fault
wrapper, unmanaged wait trace or live autologin in those factory roots.
Of 74 package-owned files compared between the original and fixed live
roots, only `bin/citadel-dock` changed. A host check of the extracted
connection loop with scripted return codes also rejected repeated `EIO`,
`EPROTO` and `EACCES` and accepted a new attempt after refusal.

**Guest matrix.** `gmake desktop-recovery-test` passed all four boots
(`checks/qualified-desktop-recovery-test/`). The greeter returned in
**2.38 s** at startup, **3.58 s** during use and
**7.65 s** while locked. These are host observations from boot autologin
or immediately before the triggering key, including the two-second lock
probe delay and consecutive failure backoff, not kernel teardown timings.
All are below 15 seconds. One autologin, four compositor PIDs, three
classified Bastion failures, unchanged panel PIDs, four drains and a
clean final sign-out. Both Calculator and Quick Terminal were collected
by PID 1 after each in-session loss. The two delayed sleeps were cancelled
and both start files, but neither late file, were present on re-entry.
In separate boots, startup faults in `lumen-shell` (7 → 13) and
`citadel-dock` (4 → 13) each produced one service failure and one
replacement, a usable panel pair, real Files actions and clean logout.
The fourth boot used the ordinary `fixed/desktop.iso`, not a probe.
Separate in-use restarts and lock-time stops of each panel preserved
Files and the other services. After unlock the stopped service could be
started again. Five fresh menu operations, five Calculator waits and
two complete logout drains were observed, with no Vigil errors.

| Qualified probe in `build/session-probes/` | SHA-256 |
| --- | --- |
| `lumen.iso` | `aee7d29161928882a8a34adf5bcd1ec4dab213201ee13bd18bea9f8468d45ebf` |
| `lumen-shell.iso` | `7e545ea256e46287ec29ca42439761cf58545e020f069bd77010271678c39bfc` |
| `citadel-dock.iso` | `ddc6ddcfd694b855abe2edd22985f3437bddb7499680c91d806ff33ded11d4c3` |

**Interrupts.** The [foreground checks](v2-sessions.md#foreground-witnesses)
no longer use elapsed time to decide when the untraced console or traced
guests are ready. `tools/test-job-control.py` on the server observed four
different foreground `stsh` PIDs (7, 10, 18, 23) readied and interrupted
with signal 2. The earlier `echo` then `exec sleep` prototype passed but
left an interval between the marker and exec; the final witness blocks in
`read` without changing executable. The trace runs matched four sleep
execs and SIGINTs on the console and four each on Quick Terminal and
Terminal. The six-visit installed trace matched all seven foreground
sleep interrupts (including account creation) separately from six
background cancellations. See `checks/console-read/`, `checks/jobs-trace/`
and `checks/six/`. After moving the serial boundary from the start of
typing to immediately before Enter, reran the live console, both traced
graphical terminals, the two-account installed server `--jobs` check
and three traced installed desktop visits (`checks/boundary/`). All passed.
The four-boot matrix and six-visit run predate that last harness change.
Ordinary untraced graphical PTYs still use the timing fallback. This
doesn't qualify encrypted media or Herald transactions.

**Installed workload.** `gmake session-endurance-test` passed three visits
on `fixed/desktop.iso` and six on `trace/desktop.iso` in separate UEFI
installations. Each run started at `river`, alternated with `reed` and
signed out through the last greeter. Nine and eighteen app waits
respectively, three and six armed jobs cancelled with no delayed writes,
one drain before every replacement. All matched Monitor samples showed
9 tasks, 7 service rows, no reported issues and no old shell or zombie
matches. The serial replay, masked screen comparisons, per-visit file
bytes and owners and both offline checks per installation passed. See
`checks/qualified-session-endurance-test/` and `checks/six/`. Both used
the reviewed scope fallback. A cleaner direct-cancellation path is a
synthetic checker control only. This is **not** a 100-visit guest
run: the 100-visit negative tests are synthetic.

Replaying creation/exit records at all seven greeters in the traced
run showed the same shell, dock, Chronos, DHCP and SSH service PIDs,
plus one new Bastion each time. This cross-check covers traced images
only. It doesn't count unreported threads or replace the kernel's final
membership check.

**Host regressions.** The two Vigil fixtures, the 28 shell tests
(`gmake -C user/bin/stsh host-test`), console, account and lifetime fixtures,
all three new evidence checkers, app lifecycle, boot integrity, installer media,
desktop package and soak checker tests passed. Negative replay also
rejected missing or repeated events in the actual recovery logs. The
workflow runs host fixtures, not these local development ISOs.

### Read-only login-scope review

Historical findings on the previous build. Both were addressed in the
[local PID and power pass](#143-power-and-resources) below.

The stop scan and `sched_add` serialize on the scheduler lock. A creation
already in flight can succeed; publication transfers the generation and
pending stop. This does not imply that no user instruction ever runs.
Exec requeues the recorded stop, adoption doesn't change membership, and
linked zombies still count. Vigil retains the generation on timeout or
operation failure, retries cleanup and blocks replacements until the root
wait and zero count. A stuck member can therefore block that service
indefinitely. The lifecycle and Vigil launch fixtures passed; their mocks
do not prove every SMP interleaving.

1. **Positive PID range (open).** `Aegis/kernel/proc/proc.c:proc_alloc_pid`
   increments a `uint32_t`. `sys_login_scope` limits the generation but
   packs the full child PID. [Vigil](../user/bin/vigil/main.c) narrows the
   low word to signed `pid_t`, retaining the generation only for a positive
   PID. At `0x80000000` a published root can be treated as failed and lost
   to the next retry. Other process creation consumes PIDs independently
   of login generation. This is a source finding, not an observed guest
   overlap. Fix at allocation **before publication**, with a tested
   exhaustion policy across creation and waits, not just a userspace cast.
   Ask before changing Aegis.
2. **Shutdown (open, F1).** Vigil's `shutdown_all` waits for service
   roots and sends final kills, not a verified zero for retained login
   generations. `end=clean` is not proof that descendants stopped before
   sync. The logout and recovery results don't cover this separate path.

### Host sanitizer diagnosis

On macOS 27.0.1 arm64 (26A434), Apple clang 17, the unmodified default
`python3 -B test/cap_authority_test.py` and
`python3 -B test/tty_pgrp_authority_test.py` in Aegis compiled but timed
out running at 30 and 15 seconds. A minimal `-O1 -g -fsanitize=address,undefined`
binary that writes a marker immediately in `main` also timed out without
the marker. Sampling showed ASan shadow setup entering dyld shared-cache
inspection, then malloc interception and a recursive initialization lock.
This points to runtime startup, not slow fixture logic. UBSan-only controls
(`SANITIZERS=undefined` and `HOST_SANITIZERS=undefined` respectively)
passed in under a second each. **ASan unverified.** No changed sanitizer
defaults, timeout increase, toolchain installation or kernel edit.

**Rollback.** Use the full preserved `lifetimes/handoff` pair to compare
the dock regression. Never publish or install probes. No pins, release
media or signing settings were changed.

## 14.3 Power and resources

**Local, unpublished.** `P=build/v2/power` in LoricaOS. The previous
`build/v2/recovery/fixed` pair is the pre-power control. `P/final` has
the new userspace and original kernel; `P/pid` is the matched pair with
the narrow Aegis fix. Build directories and captures are local, not
tracked distribution inputs. Use GNU Make 4.x (`gmake` here), the
development x86 musl wrappers, x86-64 ELF binutils, GNU coreutils,
e2fsprogs, mtools, xorriso and Homebrew QEMU on macOS. Firmware here
was `edk2-x86_64-code.fd` and `edk2-i386-vars.fd` in
`/opt/homebrew/share/qemu/`.

| `P/pid` input | SHA-256 |
| --- | --- |
| `desktop.iso` | `df04987edfb92812b115b15855a755c3c5dfb36ef56f050ff6c1e6aa6757c2a7` |
| `server.iso` | `51bcd657fc1db7f1b281a9b28073a794bb3f2eff95e7dc13a581a030bb37a605` |
| `aegis-stripped.elf` | `c3615e04df134eaa0ed287b8fe6880e95f4fcd352f9cb2d34ac2700afd034695` |

**Aegis.** Production PID allocation stops after `INT32_MAX`. No recycling;
creation returns `ENOSPC` before publication. Process and thread creation
preserve the existing transient live-task limit. `python3 -B
test/process_lifecycle_test.py` and `python3 -B test/process_authority_test.py`
passed. Used separate copies of the last passing build inputs in Aegis
`build/pass143/pid/{x86,arm}`; compared both kernel trees with current
sources. `gmake test` and `gmake -f Makefile.arm64 test` (arm64 `CC`,
`LD`, `NM`, `OBJCOPY` from `aarch64-elf-`, `QEMU_EFI` set to
`edk2-aarch64-code.fd`) each passed 46 guest checks and their no-init
smokes. Existing RWX load-segment linker warnings remain. ARM64 test ELF:
`d8d2103467c4d304f541f2a881927bf3c21873139a31e5424c1523fe19b530e1`.

`MAKE=gmake python3 -B test/pid_boundary_test.py build/pass143/pid/x86`
and the corresponding `arm --arm64` run with `CROSS_COMPILE=aarch64-elf-`
both passed. The isolated test advanced the cursor only after init,
created an ordinary and a supervised child, waited on the last two
positive PIDs in reverse order, and checked repeated refusal before and
after the waits across clone, vfork, threads, scoped fork and spawn.
No test switch in the production ELF. See `*-suite.log` and
`boundary-*.log` in the Aegis pass directory.

**Assembly.** Used the existing matched handoff with new Vigil, shutdown
and reboot, removed the standalone reboot grant and overlaid the rebuilt
Lumen, shell and Settings packages, checking ownership and database rows.
Used the verified local ELF selection, refreshed release identity and
update payload, rebuilt both installed ESPs and checked both padded slots,
the boot ELF, live root and expanded factory snapshot. `e2fsck -fn` passed.
The later Herald compatibility and Settings simulation tests use separate
disposable inputs; **neither** was substituted into this pair.

**Power.** [Commands and checks](v2-sessions.md#machine-power-transitions).
The first `gmake power-test` on `P/final` and the repeat on `P/pid`
passed RESET, manual re-entry and S5. The final run on `P/pid`
(`P/checks/cold-power.log`, `cold-power/{desktop,console}/`) also
booted a cold copy of each S5 disk and read the saved document after
sign-in. Each transition waited for all four server or six desktop roots
and an empty login scope. Neither profile needed KILL. Lumen reported
the outstanding background job on both desktop transitions; the final
waiter was Vigil, not Lumen. No late file. Editor and Calendar survived
cancelled review, then saved the expected text and note. One cancelled
and one confirmed request per action. Distinct boot logs, QMP guest
reasons, GPT and stopped filesystem checks passed.

The Lumen desktop/menu/wallpaper tests and Vigil launch, diagnostic
and [power fixtures](../tools/vigil-power-test.c) passed. Stuck children,
escalation, a scope error and sync/final barrier failures were **host
injections**, not hardware failures. Rebuilt the four diskless probes
in `P/probe-lab` against `P/pid/desktop.iso`. `gmake power-retry-test`
passed: confirmed signal refused, visible error, dismissal and one real
guest shutdown on explicit retry (`P/checks/qualified/retry/`).
`gmake desktop-recovery-test` passed all four boots: manual greeter in
1.41, 2.62 and 6.55 seconds for startup, active and locked compositor
loss, then independent startup and in-use/locked panel recovery
(`P/checks/g3-recovery.log`). These are short regression cases.

**G2.** `gmake session-metrics-test` passed six installed visits on each
of `P/final` and `P/pid`. For `P/pid`, see `P/checks/pid-session-metrics-test.log`
and its capture directory. Instrumented init SHA-256
`1cf6dd9bec0953a3365244ed10b5064743028f7b6bf541c2437e7df09c134763`.
The [measurement contract](v2-sessions.md#resource-measurement-contract)
was set before sampling. All 12 scans passed (median 6,218 µs). Calibration
showed no free-memory loss on reservation, 4,104 KiB after first touch,
and an extra 4,096 mapped KiB for the alias without another physical
allocation of that size. Residuals: +8 mapped, −16 free KiB. RSS unknown.

| PID build after two warm-up visits | Samples | Processes | FDs | Mapped KiB | Free KiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| `river` | 2 | 8 | 39 | 34,508–34,512 | 1,482,884–1,482,888 |
| `reed` | 2 | 8 | 39 | 34,508 | 1,482,888 |
| Greeter | 4 | 7 | 24 | 23,392–23,396 | 1,490,044–1,490,048 |

Each six-visit installation had 18 verified app waits, five account
switches and six armed job cancellations through the final greeter.
No descriptor drift, service replacement or threshold breach observed.
Only two comparable desktop samples per user: not proof of no leak.

**G3 control, not exit qualification.** Ran
`python3 -B tools/test-soak.py "$P/soak-pilot/soak.iso" "$P/checks/soak-pilot" --seconds 120`
and the corresponding `soak-control` run at the 600 s default. Identical
private live roots; boot arguments and host expectations matched.

| Duration | ISO SHA-256 | App cycles | Clock samples / distinct | Heartbeats |
| --- | --- | ---: | ---: | ---: |
| 120 s | `7aaf96937ea74b3084498f16671b2946d021ae1fed7f5d6a2be80fcf9618ec72` | 80 | 5 / 3 | 12 |
| 600 s | `268f8770b3eb1af5cf992d29ffca980cc2cf501f09319b34361306bfc59a68e5` | 401 | 22 / 11 | 60 |

Both passed five progressing workers and clean waits. Control totals:
101 Calculator, 100 each Terminal, Editor and Monitor; 8,770 shared-memory
cycles, 211,102 file cycles, 36,708 fork/wait cycles and 24,684 pipe
round trips. No worker errors. The old Pass 13 control also replayed
successfully and was rejected as a one-hour run. The one-hour and
100-visit evidence tests were synthetic only. Do not add independent
runs to claim the [roadmap targets](v2-roadmap.md#session-endurance-targets).
Full G3 remains gated by C7: current presentation tracking does not
authorize instance-specific Force Quit.

**Rollback.** Compare with the full preserved `P/final` pair for the PID
change or `build/v2/recovery/fixed` for power. Rechecked those manifests,
`P/pid`, `build/v2/lifetimes/handoff`, `build/v2/wave3/candidate`,
`build/session-probes` and `P/probe-lab/build/session-probes`. Do not
install probe media. No release, public pin update or publication.

## 14.4 Update fixtures

[Decision record, limits and commands](v2-updates.md). `P` as above.
`tools/test-boot-assets.py` checked both 8 MiB development ESPs. Desktop
had 253,952 free bytes; server 254,464. Verified the pinned Limine
archive, enrollment, both slots and recovery. Six separate one-byte
changes to server fixture assets were rejected without changing those
copies. The production updater's `HOST_SELFTEST` accepted matching
slots and rejected a changed padded byte on both disk-shaped fixtures;
before/after SHA-256 agreed.

On an isolated x86-64 server install, the first local package run
(`P/checks/update-compat.log`) refused an unknown schema, a desktop-only
package and a downgrade. A different kernel stayed pending, an unknown
transaction refused rollback without changing the protected payload, and
restoring only the fixture state allowed authenticated rollback. The
matching kernel finalized and the next manual sign-in worked. The
user marker and entire ESP survived every checkpoint. The altered ELF
was the old `P/final` kernel, not a synthetic corruption.

Repeated on a new disposable disk with the final Herald sources and a
one-package **signed local `file://` catalog** for the matching update.
`gmake update-compat-test` passed six manual disk boots and the refusal,
rollback, sync, upgrade, completion and cold reopen checks. Compared the
release files, update ELF, package DB row and archive hash, ownership
list, state and pending marker. Checked the entire ESP and user document
at every stopped-disk checkpoint. The test key was ephemeral, and only
its public point went into the fixture client. See `P/checks/update-catalog.log`
and `P/checks/update-catalog/{refused,changed,unknown,rollback,same,reopen}.log`.
The package version `2.0.1` is synthetic, not a release version change.
No new kernel was activated. Herald's parser selftest, mocked authorization
tests, local kernel selection, install-media, package and release fixtures
passed. For `test-local-kernel.sh` use GNU Make 4.x on `PATH`; Apple's
3.81 could not parse the project Makefile.

The [Settings simulation](lumen-settings-pass144.patch) used the offline
16-app handoff and a separate diskless manual-login ISO, SHA-256
`a39b2848b011c4d9872c233f3f75d4cda5be9674f9001093281df2dfe34237a2`.
The normal build matched the pre-preview ELF. The preview build had the
same capability file. `test-settings.py --update-preview` showed all six
distinct states and restored the System content after cancellation. The
ordinary 1280×800 Settings check also passed (12 pages, search, restart
cancel, theme, panels and reopen). Evidence in `P/checks/settings-preview`
and `P/checks/settings-pages`. No live update or restart control added.

The host policy model is not a firmware trial. Review C/F/I before
integrating a boot selector or offline rollback. The Linux chroot
regression compiled but could not enter `chroot` as the unprivileged
macOS user. No elevated host run, full Chancery catalog, encrypted or
journaled update, offline repair, arbitrary power-cut matrix or hardware
boot was qualified. Release publication remains on hold.

## 14.3 App actions and publication

**Local x86-64, unsigned.** In LoricaOS, `D=build/v2/continuation`,
`P=build/v2/power`, `C=$D/checks`, `B=$D/lab/build/session-probes`.
Same macOS/QEMU, UEFI firmware, musl wrappers and fixed Aegis as
[the PID pair](#143-power-and-resources). The **rollback** is the whole
`P/pid` pair, not a mix of headers and executables. No kernel change,
new grant, wire change, release pin change, release signature or upload.

| Test input | SHA-256 |
| --- | --- |
| `D/pilot/desktop.iso` | `71c7ee0dc02faa7698a8dc733f85f75159f7564ef04d8820fe3ef3723b1ee2d0` |
| `D/pilot/lumen.hpkg` | `9d86694bbcdecce73607def2afe0f75a5eb6677e85d2516c09ef66d248ceec14` |
| `D/pilot/lumen` | `4e5d496f1734854bb176e648019dbefc624ce0687826538ed46859a8fef74f3e` |
| `B/actions.iso` (diskless only) | `504b39497c524ac03c82cc88ac12824be7d9be162f12f08b27a1bbcc6524a075` |

Built from the attached Lumen sources and a copy of the local 2.0.0
SDK with Glyph's updated `launch.o` and `launch.h`. Compared the
unsigned package against `P/pid/desktop.img`: only `/bin/lumen`
changed. Updated its archive digest in a **copy** of the development
root, checked the filesystem, rebuilt the install module and optical
media, and compared the kernel and embedded ESP with the controls.
`gmake session-probe-media` ran in `D/lab`, matching the normal
builds first. Neither the probe client nor a draft or Herald wrapper
is part of `D/pilot/desktop.iso`.

**C5–C7.** `gmake app-actions-test` passed
[Quit and local confirmation](v2-app-lifecycle.md#close-quit-and-unanswered-requests).
In `C/actions/actions.log`, launch 1 kept both edits on Cancel and
closed only its second window with Alt+W. A short delay on launch 2
did not open a prompt. A late reply and a same-title replacement each
withdrew a selected prompt. Lock invalidated a pending request. Enter
cancelled the next offer. On a new request, explicit confirmation
targeted only launch 2 (PID 14): one signal 9, terminal status and
wait. Launch 1 still answered, then quit. Launch 3 closed two windows
and exited once. See `C/actions/{recovery-selected,force-default,survivor}.ppm`.
This is evidence of an unanswered request, not a universal hang detector.
The ordinary `test-session-lifetime.py` Files/Terminal and adoption
ordering control passed (`C/ownership`). The Lumen portable tests and
Glyph host suite passed with UBSan, not ASan.

**Concurrent clients.** `gmake app-capacity-test` on `B/actions.iso`
filled all eight connections (two panels plus six two-window clients).
The seventh application received status 2 and exited before its first
frame. After one Quit the slot served a fresh two-window launch. Every
survivor answered and was waited exactly once. Lumen refused app-wide
Quit for a Files-launched Editor. It still saved the note and closed
via Alt+W; only Files waited for it. `C/capacity2/capacity.log` and `client-limit.ppm`
are the passing evidence. `C/capacity.log` records a harness error copying
the log to a directory instead of a file; that run is not counted.

**E5.** `test-draft-recovery.py` passed the independent conflict and
account checks (`C/drafts`). `test-draft-publication.py` passed both
[checkpoint boundaries](v2-sessions.md#draft-record-proposal) on copies
of one two-user installation (`C/publication2`). Stopped before rename,
two private stage files were ignored and both ordinary clients recovered
`one`. Stopped after successful directory sync, both recovered `onetwo`.
Only the owner saw offers. Saved bytes, the original Editor file, the
other Calendar date, GPT, ESP and offline filesystem checks passed.
The first fixture build (`C/publication.log`) failed `e2fsck` during
offline injection: `debugfs` 1.47.4 can leave an unconnected directory on a
redundant `mkdir`. The shared offline helper now checks existence and
type first. Repeated replacement on a separate copy passed.

## 14.4 Package interruptions

**Not a boot-generation backend.** See the
[transaction contract](v2-updates.md#interrupted-package-recovery).
On a private `P/pid/server.iso` installation, `test-update-interrupt.py`
passed six synced stops: prepared, first deletion, first restored file,
committed before marker removal, after marker removal, and during retired
tree cleanup. Each cold boot made two authorized recovery passes; the
expected package set, release files, user marker and every ESP byte
matched. `C/replay.log`, `C/replay/*.log`. After adding byte-count checks
on file copies and both journal passes, `gmake update-interrupt-test`
repeated all six and two refusals (`C/update-final.log`, `C/update-final/`).
Neither an incomplete final entry nor a missing last backup let a valid
prefix replace the database or delete files. The initial deletion case
(`C/interrupt.log`) stopped on a missing scratch file. The rerun checks
absence explicitly instead of relying on `unlink` returning `ENOENT`.

Pending metadata here is a fixture; no package signatures were produced.
The read-only inventories of both `P/pid` ESPs matched the preceding
report byte for byte. The policy model, Herald parser and mocked admin
tests passed. The Linux chroot suite was compiled only on this unprivileged
macOS host. No arbitrary power-cut, torn rename, hardware, encrypted root,
journaled migration or offline rollback qualification. C/F/I are still
review decisions, not permission for an EFI writer.

The separate `test-release.py` synthetic catalog check stopped at missing
`mke2fs` on the default macOS `PATH`. It used its own temporary fixture
key, not a release key. No catalog or release was signed for distribution.
The signed update workflow from the preceding pass was not repeated.

**14.4E, host files only.** The [paired generation fixture](v2-updates.md#paired-generation-fixture)
passed three comparisons (`C/generations-final/{server,desktop,same}.log`).
Compared `P/final` to `P/pid` for server and `P/final` to `D/pilot` for
desktop. A changed-kernel root was not interchangeable with the old ESP
even when the server Herald DB did not change. Compared `P/pid` to
`D/pilot` for same-kernel desktop: identical ESP, different Lumen package
and different factory root. All 74 owned payloads and their owner lists
matched the corresponding live desktop. Both staging orders rejected
partial/mismatched sets; reference replay, stale confirmation, two failed
attempts, fallback and fresh confirmation passed. The trial witnesses
were synthetic. Duplicate inputs, a changed kernel labeled same-kernel
and a desktop candidate in a server trial were rejected (`reject-*.log`).
This did not run a guest boot selector.

## 14.3 Endurance campaign

Run one guest at a time, using [these controls](v2-sessions.md#scaling-the-guest-checks).
The session, panel, power and churn runs are distinct. Never sum short
controls to claim a longer uninterrupted run.

**Original churn controls.** x86-64 QEMU TCG, four vCPUs, 2048 MiB. `D/soak-120`,
`D/soak-600` and `D/hour` use the identical root, ESP, firmware module
and kernel. The root hash is
`8346e78d69de1161081edf39e16900f23002f3b18e048d6720952abb07696876`.
`D/soak-3600` was an independent rebuild with a different root hash
and wasn't used. The two short runs passed `test-soak.py` and a
replay with the stricter no-duplicate-PID and no-restart checks.
`C/soak-120`, `C/soak-600`: 12 and 60 complete ten-second reports,
five successful worker waits each and zero reported errors.

| Duration | Visible app cycles | Shared mappings | File cycles | Fork/wait | Pipe | Clock samples |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 120 s | 80 | 1,754 | 43,038 | 7,350 | 4,976 | 5 |
| 600 s | 398 | 8,843 | 206,668 | 36,654 | 24,771 | 22 |

**Installed control.** `C/locks-six/` and `C/locks-six.log`: six
alternating visits, five identity changes, six lock/resume comparisons,
18 exact app waits, six armed-job cancellations and six final scope
drains. The Editor pixels returned after every unlock. The 12 scans
had a median cost of 7,324 µs. After two warm-up visits the desktop
had eight processes, 39 descriptors and 34,516 mapped KiB. Greeters
had seven processes, 24 descriptors and 23,396 mapped KiB. Free memory
varied by at most 4 KiB at like points. RSS remains unknown.

**Power control.** `C/resets-two.log` and `C/resets-two/`: one new
desktop installation, two QMP guest resets followed by a guest shutdown,
18 service waits, three scope drains and a cold sign-in on a copy.
Cancelled each menu request before confirming from Settings. Verified
both saved documents, one new marker per transition, no late file,
identical ESP and stopped-disk checks. The server power control remains
the unchanged `P/pid` run above.

**Crash control.** `C/recovery/desktop-recovery.log`: startup, active
and locked Lumen loss returned to the manual greeter in 1.42, 3.55
and 6.54 seconds respectively. No stale unlock. The fourth login closed
cleanly. Separate shell and dock pre-connect failures each produced one
automatic replacement, a fresh Files action and a complete logout.
The ordinary `D/pilot` desktop passed four independent panel replacements
(each panel in use and while locked). A second manual login could still
launch Calculator and create a new folder through Files. Replay rejected
a duplicate PID, a stale folder action and a missing unlock.

**Full runs.** Use `C/full/` for the longer runs, not the control logs.
The first matching hour ISO was `D/hour/soak.iso` (SHA-256
`db704479c3f4ac9d9f2114c634f0c83bb33854a89ef485c91ad5c25fcd46ca88`).
Checked all four boot modules inside each optical image, not just the
build directories. The hour and 600-second Limine configs differ only
in `soak_seconds`. The additional 1,000-app minimum applies to the
hour guest itself.

**First hour rejected.** `C/full/hour.log` and `C/full/hour/`: the guest
finished 3,600 seconds, 2,391 visible app waits and five worker waits
with no worker errors. At 3,110 seconds the complete fifth counter was
immediately followed by `[LUMEN-SRV] accepted fd=11` and two line endings.
All 360 sets of counters advanced in independent inspection, but the
strict checker rejected that joined record. Original `serial.log` SHA-256
`864cf9c12286978e9ddc661973f9f53ea1d4adc31cd3004b9f7ce68812ee4b4f`.
No repaired log counts as a pass.

**Replacement controls.** `D/aligned/{120,600,3600}/soak.iso` use the same
kernel, firmware and ESP as above. Only the test worker and ext2 metadata
changed on a copy of the original root. The new common root SHA-256 is
`666265b95569ebe08d8693580dcd8545585427ee36fdc0bfc9a4a571d603c7a7`.
Checked each ISO's four boot modules, the duration-only config difference
and `e2fsck -fn` on the zero-extended root. The worker now emits the
whole heartbeat and newline in one page-contained write. Host checks
covered interruption, short writes, maximum counters, stalled and failed
workers. The checker still rejects joined or duplicate fields.

**20 installed restarts passed.** `C/full/resets.log` and
`C/full/resets/{installed,cold}.log`: on one newly installed desktop
disk QMP reported 20 `guest-reset` events then `guest-shutdown`.
Replayed all 21 installed boots independently: one manual greeter, Lumen
and both panels per boot, 21 default cancellations, 126 exact service
waits (six per transition), 21 Bastion scope drains and 21 syncs.
All job markers and saved documents matched, no late file, ESP unchanged,
GPT and `e2fsck -fn` passed. A separate cold sign-in on a copy after S5
read the original document. Not 20 independent installations.

**50 panel replacements passed.** `C/full/panels.log` and
`C/full/panels/panel-recovery.log`: 25 shell and 25 dock replacements
in a single live session. One pair was stopped during lock and started
after authentication. Each old PID matched its service and TERM; only
the expected row changed. One Files instance stayed open throughout.
The fifty checks plus a second login produced 51 distinct folder actions,
53 direct app waits and two scope drains. These were explicit service
controls, separate from the two pre-connect crashes.

**First 100-visit run rejected by the checker.** `C/full/visits.log`
and `C/full/visits/` are retained. All 100 visits reached the next
greeter, with 300 app waits and 100 identical Editor before/after
comparisons. The offline filesystem check passed. At visit 15, Lumen
logged `session resumed` before Bastion logged `unlocked`. Bastion
authenticates and writes `U` before logging; Lumen can read that byte
and log first. The [checker](../tools/test-session-endurance.py) and
[app-action replay](../tools/test-app-actions.py) now allow either
order within each pipe handoff, not across the locked interval.
The first run stopped checking per-visit files at that point; its
temporary disk was not retained, so this is **not** a passing run.

**Second run stopped on visit 36.** `C/full/visits-2.log` and
`C/full/visits-2/` retain 35 completed visits and the failing frame.
`failure.ppm` shows `grep v36 .job`, not `grep v36 v36.job`. The shell
reported `.job: No such file or directory`, so the conditional foreground
sleep never ran. The sampler saw only the background sleeper (PID 692).
The frame does not establish where the three characters were lost.
The [measured driver](v2-sessions.md#foreground-witnesses) now waits for
both jobs in separate steps. Replaying the recorded samples matched the
foreground SIGINT and background cancellation PIDs in the six-visit
control and all 100 and 35 completed visits respectively. The incomplete
visit failed before Ctrl+C in replay. No input retry, disk qualification
or new guest pass is implied by that replay.

**Measured six-visit rerun passed.** `C/full/locks-six.log` and
`C/full/locks-six/` use `D/pilot/desktop.iso` and the revised input
checks. All six fresh foreground PIDs matched SIGINT and the six distinct
background PIDs matched logout cancellation. Six Editor comparisons,
18 app waits, six scope drains, the final greeter and stopped-disk checks
passed. Twelve scans, median 10,905 µs. After warm-up, desktops had
39 descriptors and 34,516 mapped KiB; greeters had 24 descriptors and
23,392–23,400 mapped KiB. RSS unknown. Not part of the 100-visit count.

**Third run interrupted during visit 92.** `C/full/visits-3.log` records
91 returns to the greeter and the `reed` desktop sample for visit 92.
The background terminal stopped without a test verdict. No final serial
replay, complete frame log or stopped-disk checks are available for this
run. This is neither a 100-visit pass nor a diagnosed guest failure.
Qualification needs a fresh uninterrupted run, not nine more visits.

### Remote endurance reruns

Separate x86-64 Ubuntu runner, QEMU 10.2.1 TCG; one guest at a time.
`C/fishbowl/outputs/` holds copies of the completed checks' logs and
SHA-256 manifests. The three `D/aligned` ISOs and `D/pilot/desktop.iso`
matched their original hashes on the runner. The [prebuilt Vigil pair](v2-sessions.md#resource-measurement-contract)
matched the prior normal and measured binaries. A synthetic ext2 test
rejected a wrong normal binary without changing the disk and verified
the matching replacement, filesystem and unchanged disk prefix.

**Both controls and the full hour passed.** `soak/{120,600,3600}.log`
and the corresponding capture directories: five worker waits and zero
reported errors per guest. Neither control contributes to the hour count.

| Duration | Reports | Visible app cycles | Shared mappings | File cycles | Fork/wait | Pipe | Clock samples / distinct |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 120 s | 12 | 83 | 1,715 | 68,702 | 7,228 | 5,773 | 5 / 3 |
| 600 s | 60 | 404 | 8,332 | 294,714 | 35,035 | 25,621 | 22 / 11 |
| 3,600 s | 360 | 2,435 | 49,870 | 1,801,120 | 209,979 | 157,250 | 127 / 61 |

The hour ISO SHA-256 was
`4c96377eef6a7d88d77430f77bb3a4ae0e8046f7e4223bcf6d001facad4e1e8a`.
The unchanged strict checker and a second replay of the original logs
both passed `--min-cycles 1000`. All 2,435 app waits had distinct PIDs:
609 each for Calculator, Terminal and Editor, 608 for Monitor. Both panels
stayed up. This is the diskless workload, not an installed session test.

**Installed control passed.** `sessions/6.log` and `sessions/6/`: six
verified lock cycles, five account switches, 18 app waits, six exact
foreground interrupts and background cancellations, six scope drains
and a final greeter. Offline checks passed. Median scan 1,455 µs over
12 samples. This installation is separate from the long run.

**100 installed sessions passed.** `sessions/100.log` and `sessions/100/`:
one fresh UEFI installation, one disk boot, 50 visits per account, 99
switches, 100 sign-outs and 101 greeters including the initial one.
The run took 73 min 29 s including Setup and offline checks. All 100
lock cycles restored the exact Editor pixels. Replay matched 300 app
waits, 100 foreground interrupts and 100 distinct background job pairs
cancelled via Vigil's reviewed scope drain, generations 1–100. The
additional foreground interrupt was for account creation. GPT, `e2fsck -fn`,
per-visit file bytes, owners, service snapshots and absence of late writes
passed. The interrupted runs contributed no visits.

Of 200 idle scans, the first two desktop/greeter pairs were warm-up.
Median scan across all samples was 1,404 µs, maximum 4,133 µs. No
descriptor drift or memory threshold breach. RSS was not measured.

| Post-warm-up phase | Samples | Processes | FDs | Mapped KiB | Free KiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| `river` | 49 | 8 | 39 | 34,512–34,516 | 1,482,880–1,482,884 |
| `reed` | 49 | 8 | 39 | 34,508–34,516 | 1,482,880–1,482,884 |
| Greeter | 98 | 7 | 24 | 23,392–23,400 | 1,490,040–1,490,044 |

The two remote jobs exited successfully. All 20 log files matched their
SHA-256 manifests after transfer. These runs cover the development images
above, not the combined experimental ISO, physical hardware or ARM64.

## Experimental combined desktop

`build/v2/experimental/loricaos-v2-experimental-x86_64.iso`, SHA-256
`552744125fddae7e240fb838be41efde1dd7d880792b6fe8d31f9d35a81ab11b`.
One local, unsigned x86-64 build with the pilot desktop, current Herald,
`lorica-update` and `adminpw`, the simulated Settings update page and
four separately installed optional packages. The desktop meta-package
dependencies and release pins are unchanged. The ISO and its installation
template matched on 22 components and 89 owned files. Checked the live and
factory filesystems, both boot paths, module hashes and installer descriptor.

From that directory, `sh run.sh live` checks the digest and boots without
a disk or network. `sh run.sh setup` creates a new 256 MiB test disk;
`sh run.sh disk` boots it without the ISO after Setup. See the adjacent
`README.md` and `manifest.json`. No test uses an existing VM disk.

QEMU on the exact ISO (`logs/` inside that directory):

- `desktop.log`: `test-desktop.py --launcher --windows` passed launcher
  search, Files and Editor menu actions, tiling, minimize and restore.
- `extras.log`: Feeds offline, 2048 undo, Snake play/pause, Minesweeper
  reveal, six distinct simulated update dialogs and dismissal. Five
  matched waits including Settings Quit, followed by a clean sign-out.
- `power.log`: `test-power.py --desktop` installed on a private 192 MiB
  disk, observed QMP guest reset and shutdown, verified both documents,
  ESP and offline filesystem, then signed in on a cold copy. No live
  autologin on disk. No update, encryption or physical hardware claim.

This smoke test does not transfer the [G3 endurance results](#143-endurance-campaign)
to the combined image. Nothing was signed for release or published.

### Vertical motion on hover

Tested the exact combined ISO above. Two effects can look similar:

- **Inside the guest.** Diskless QEMU 10.2.1 on x86-64 Linux, standard
  VGA, 1280×800, no host presentation. Compared before/over/leave
  screenshots, excluding the software pointer and panel clock. The
  Files dock icon moved up three guest pixels. With **Settings → Desktop
  & Dock → Lift dock icons on hover** off, Files and Settings stayed
  in place and still highlighted. This is the intentional `iy-lift`
  in `citadel-dock/src/main.c`.
- **Outside the guest.** Replayed one frozen Files frame through
  [QEMU 11.0.2's Cocoa crop-and-draw method](https://github.com/qemu/qemu/blob/v11.0.2/ui/cocoa.m#L553-L574)
  in a hidden macOS view. No running guest or changing input image.
  AppKit returned fractional regions at noninteger scales. Core Graphics
  rounds the source crop outward to integral pixels before drawing it
  into the requested region. The top of the N in **New folder** shifted
  by up to two backing pixels at 2.3625× (3024×1890), one at 1.5×,
  and zero at 1× and 2×. Drawing the full image with clipping instead
  matched the full redraw for all 28 tested bands at 2.3625×, but not
  for every band at 1.5×. See the [upstream report and proposed patch](https://lists.nongnu.org/archive/html/qemu-devel/2026-06/msg03288.html).

At native guest resolution, the tested text and symbols in Overview,
the tray, launcher, Files toolbar, sidebar, close button, menu, Calculator
and Settings had zero vertical displacement. Matching vertical edges
detected all 40 synthetic shifts (±1 and ±2 rows on ten regions).
A second boot sampled 430 frames during 40 pointer transitions across
Overview, New folder, the Files sidebar and Calculator. No measured
label shift. The pointer itself wasn't detected in 20 samples during
Files repaints; that is distinct from text moving.

Local evidence: `C/fishbowl/hover/` (`report.json`, `redraw.m`,
`redraw.log`, `comparison.png` and selected guest frames). This isolates
a macOS scaling artifact, not the user's exact window state or a physical
display test. Compare windowed with **View → Zoom To Fit** unchecked
against the scaled window before changing the guest.

## Lorica Sans and Lorica Mono

![Native QEMU crops of Editor, Files, Terminal and Scientific Calculator](v2-fonts.png)

The [desktop package](desktop-distribution.md#what-belongs-where) owns
exactly two font files. They match the uncommitted `codex/v2-fonts` assets
byte for byte; the internal family, full and PostScript names are Lorica's.
No compatibility copies, symlinks or post-package font staging.

| File in `/usr/share/fonts/` | SHA-256 | Mapped characters |
| --- | --- | ---: |
| `LoricaSans-Regular.ttf` | `cb5f3690463492fe4bed7ca7203fa1f79acb76eb131de07de2438cacdeca52a5` | 215 |
| `LoricaMono-Regular.ttf` | `8d975f76bc1bc3f05032eca2a30594d7aeee8af65864d482c9531007caab70bc` | 130 |

Glyph 2 and the OS copy use the same lookup for measurement and painting.
Mono supplies π and ✓ to Sans. Accented letters borrowed from Sans stay
within one Mono cell. Neither face contains the radical, superscript y
or the down-pointing triangle: [the app handoff](v2-font-clients.patch)
uses `sqrt`, `x^y` and `more ↓` without changing actions. This covers the
checked desktop labels, not arbitrary Unicode documents. Uncovered
characters still use a replacement glyph. The fonts do not embed license
terms; confirm distribution rights before publication.

**Local x86-64 preview.** `build/v2/fonts/preview/loricaos-v2-fonts-x86_64.iso`
(`ce2ab9dc41b5cf43e955100c5cf64c8c3fa3a7b0d32bc98958c290139c4fc70d`).
`sh run.sh check` verifies it and `sh run.sh live` boots it from that
directory. The previous [experimental ISO](#experimental-combined-desktop)
is the unchanged comparison image. This is a fresh image, not an in-place
upgrade for existing installations.

Replayed the 16 source handoffs, rebuilt the SDK, 22 components and the
three OS graphical tools on `fishbowl`. Reused the earlier development
server base with the experimental userland updates, Aegis and ESP. As
before, the preview includes four optional apps and the simulated Settings
update page. A separate `bash tools/build-desktop-packages.sh x86_64 image`
build produced the normal 18 components plus `desktop` in
`build/v2/fonts/default-image/`. Of the common payloads, only the Settings
binary differed. No release pins changed.

**Checks on the preview** (`logs/`, `manifest.json` and `packages/` beside
the ISO):

- Both extracted filesystems passed `e2fsck -fn`, the installation
  descriptor, kernel, boot module, font byte, package record and ownership
  checks. All 89 owned files matched. All 24 graphical executables on the
  live image and 23 in the factory template reference both paths. Setup is
  live-only; the headless probe needs neither path.
- `tools/test-desktop.py --launcher --windows`, `tools/test-design.py --glass`
  and `tools/test-job-control.py --desktop` passed. Separate 800×600 and
  1920×1080 boot overrides with identical rootfs bytes also passed the
  design test. Verified a saved document, the Files default-app checkmark
  and its removal, both terminals, four optional apps, six distinct update
  simulations and sign-out to Bastion.
- `tools/test-power.py --desktop` installed to a disposable virtual disk,
  observed guest reset and shutdown through QMP, checked the stopped
  filesystem and reopened the saved document after a cold sign-in.
- `make -C user/lib/glyph test` and Glyph's paired host tests checked
  actual glyph masks against the replacement glyph and Mono bounds at
  12–32 px. The full Glyph suite used `HOST_CC="gcc -Wno-error=unused-result"`
  for unrelated existing `write` warnings in the menu client. Lumen,
  Bastion, Applications, shell, Calculator, Monitor and Network Manager
  host checks passed. Package, candidate, installation media and release
  fixture tests passed, including rejection of stale paths and extra fonts.

The site review and strict manual build use the same two files. No site
deployment, signing, ARM64 run, hardware test or release qualification.

## Afterglow

**14.9 + 14.5 · [Walkthrough and screenshots](v2-afterglow.md).**
Local, unsigned x86-64 preview, **43,008,000 bytes**.
`build/v2/afterglow/preview/loricaos-v2-afterglow-x86_64.iso` SHA-256:
`43bf8ed8a87444666ae683846bfc2f9f2819894e2bb9312e7fee9a594d70db2e`.
Keep the [font build](#lorica-sans-and-lorica-mono) for comparison.
Both local `sh run.sh check` invocations passed. No new kernel, ESP,
release pins, signing or publication.

![The dark desktop in a live QEMU guest](afterglow/desktop.jpg)

### What changed together

- Glyph, its OS subset, Lumen, Bastion, the shell, Citadel dock and
  Applications use the Lorica font pair, revised controls and new
  artwork. Headings use extra coverage at the same advance, not a new
  font file. Lumen ships the dark and light prints and the earlier
  landscape. `tools/render-afterglow.py` in Lumen generates the first
  two with NumPy and Pillow. [The OS renderer](../tools/afterglow.py)
  uses Pycairo and Pillow for [20 RGBA application tiles](v2-afterglow.png).
  These are offline artwork tools, not runtime or packaging dependencies.
- Lumen handles release-to-commit frame controls, one resize request
  per grip drag, keyboard arrangement and the searchable window gallery.
  Previews sample existing window surfaces. Window activation uses the
  desktop ID, not the title or icon. The [dock's pin heuristic](v2-app-lifecycle.md#identity)
  is still not verified app identity. No v2 protocol change.
- The [source staging order](../tools/stage-v2-apps.py) now includes
  [Files tabs and views](lumen-filemanager-pass145.patch),
  [Editor history and replace](lumen-editor-pass145.patch),
  [Settings previews](lumen-settings-pass149.patch) and
  [named application menus](v2-afterglow-menus.patch). These are changes
  to the staged sources, not releases of their upstream repositories.
  Glyph owns the shared chooser, including folder filtering and Home.

### Inputs and verification

Replayed 16 app trees from the pinned source archives on `fishbowl`,
rebuilt Glyph 2.0.0, 22 components, the `desktop` meta-package and
the three graphical OS tools. Reused the development server base,
kernel `c3615e04df134eaa0ed287b8fe6880e95f4fcd352f9cb2d34ac2700afd034695`
and matching ESP. `manifest.json`, `packages/`, `logs/` and `screens/`
are beside the local ISO. Both extracted filesystems passed `e2fsck -fn`.
Compared the boot modules, installation descriptor, ESP, artwork, owner
lists, package records and all **91 owned files** against the build
inputs. The factory template excludes live autologin and Setup.

As before, this image includes the four optional apps and the simulated
update UI. A separate `bash tools/build-desktop-packages.sh x86_64 image`
build verified the default 19 packages and 76 owned files. Only Settings
had a different payload among common packages. This is not a clean build
from the public release lock.

Use the same package set for the manual sign-in fixtures. The light
fixtures set `light=on` and `animations=off`; the resolution overrides
are live boot settings, not installed display changes.

| Fixture | ISO SHA-256 |
| --- | --- |
| Dark, manual, 1280×800 | `9d4ab551356dcb985b74c452a3e4f96c6f1b4f9f00da51c74f5917e69bcffe95` |
| Light, manual, 1280×800 | `8fce36896ad79d96989dd99f75d53f28d47c0ff76278aa2ee23fed2fb2f024ca` |
| Light, manual, 800×600 | `73f10e5431cde06046e4a6897d432bc96aa725ba44204ed62d90c34682073533` |
| Dark, manual, 1920×1080 | `2c738f1969da3243e2d138ea1dd628e355eca154e724161546b4c8657296a3ce` |

### Results

To repeat the new test on a local autologin preview:

```sh
iso=build/v2/afterglow/preview/loricaos-v2-afterglow-x86_64.iso
python3 -B tools/test-afterglow.py "$iso" --captures build/afterglow-check
python3 -B tools/test-desktop.py "$iso" --documents
python3 -B tools/test-desktop.py "$iso" --glass dark --captures build/afterglow-glass
python3 -B tools/test-dock-icons.py --wallpaper ../lumen/assets/afterglow.png \
    build/afterglow-glass/desktop.ppm
```

For the manual light fixture use `--session --reduced-motion` with
`test-afterglow.py`, `--session --glass light` with `test-desktop.py`
and `dawn.png` for the icon comparison.

- **1280×800:** ran `make -o build/loricaos-desktop.iso desktop-test`
  with the existing preview at that path, not the release fetch rules.
  Checked Applications filtering and launch, both focused menus, a
  cancelled close, compact resizing, tiling, maximize, identical restored
  pixels outside the panels, gallery selection, minimized-window restore
  and one Files instance. The dock label appeared in both modes. The
  Files icon lifted three pixels with motion enabled and zero with it off.
  Replayed five close-control samples per mode with their lower halves
  obscured; the check rejected all ten and both wrong lift expectations.
- **Documents:** independent folder actions in two tabs, grid filtering,
  Replace All, undo to the save point, redo, save, filtered reopen and
  `diff` from Terminal passed in both modes. `--documents` separately
  checked copy, rename, overwrite cancellation, unsaved review, sign-out,
  drag to Editor and a clipboard byte comparison on the live ISO.
- **Presentation:** compared sampled title and client pixels in twelve
  apps per appearance plus every pixel of seven idle dock icons (2,423
  partially covered pixels per mode). Settings' twelve pages, sign-in,
  retry, lock/resume, Calculator and Setup cancellation also passed on
  the compact and large fixtures. Pointer changes, wallpaper, accent,
  panel propagation, six update simulations, Calendar, idle media/choosers,
  both terminals, IPv4 Preferences, Disk Utility and four optional app
  smoke checks ran at 1280×800, not every resolution.
- **Sessions:** `test-panel-recovery.py` replaced the shell and dock
  independently in use and across lock, with fresh actions and two
  accounted logouts. On disposable UEFI installations, `test-power.py
  --desktop` verified reset, shutdown and cold reopen. `test-desktop-accounts.py`
  verified A → B → A with separate appearance, wallpaper, clipboard and
  files. `test-draft-recovery.py` interrupted Editor and Calendar after
  sync, checked the other user, restored explicit checkpoints and compared
  bytes. This is not power loss inside a write.
- **Host:** Lumen normal and ASan/UBSan tests, Glyph with both fonts,
  OS Glyph, Files and Editor `make check`, Bastion, Applications, shell
  and dock checks passed. Also ran the desktop package, isolated candidate,
  release, install-media and boot-asset host tests. The Glyph host run
  used `HOST_CC="gcc -Wno-error=unused-result"` for the existing `write`
  diagnostics. The Lumen synthetic benchmark is not guest latency.

The [work plan](v2-work-plan.md) still includes cancellable operations,
Trash policy, previews, multiple documents, wider accessibility and
scaling coverage, and the full per-app matrix. No new endurance campaign,
physical hardware, ARM64, published-input CI or release qualification.

## Stride

[Desktop walkthrough](v2-stride.md) · [Timing and raw samples](v2-stride-performance.md)
· [Memory](v2-desktop-pressure.md) · [Everyday review](v2-stride-everyday.md)
· [Catalog review](v2-stride-catalog.md)

The first wave integrated [Files views](lumen-filemanager-pass145views.patch),
[file operations](lumen-filemanager-pass145ops.patch), [Editor tabs](lumen-editor-pass145tabs.patch),
keyboard menu and frame control, adaptive sizing and a
[shortcut guide](lumen-settings-pass149keys.patch). The second wave
optimized Glyph, Lumen and client damage handling and applied the
[everyday](v2-stride-everyday.patch) and [catalog](v2-stride-catalog.patch)
reviews. The [handoff list](../tools/stage-v2-apps.py) orders the app
patches. These are changes for the owning repositories, not new releases
of the external clients.

### Images and build

On `fishbowl`, staged all 16 app trees, rebuilt the local Glyph 2.0.0
SDK, 22 components, `desktop` and the three OS GUI tools. The unsigned
preview includes the four optional apps and simulated Settings updates.
Verified 23 packages, 91 owned files, the live and factory filesystems,
boot modules, factory descriptor and unchanged ESP. The separate default
`tools/build-desktop-packages.sh x86_64 image` check verified 19 packages
and 76 owned files; that is not the benchmark ISO. Same development
server base and Aegis image as Afterglow (kernel SHA-256
`c3615e04df134eaa0ed287b8fe6880e95f4fcd352f9cb2d34ac2700afd034695`).
No kernel edit, added capability, public release, push or pin advance.

| Guest | ISO SHA-256 |
| --- | --- |
| Live dark, 1280×800 | `86a556d2b70e7594c67744085012c685da94ff5d725cf94e3a2145c05d037bab` |
| Manual sign-in, 1280×800 | `088f08646ce2bc83907afed39e1b6b9b0e525028c572930bbaa16bb55a189555` |
| Light, reduced motion, 1280×800 | `08bf428428168e01adf4096dbf9d4159b0e57811437b3f7a9903f16e16a1d6bc` |
| Light, 800×600 | `b44a92809bd47c4fad80c9aac84e20b9bcc8a35dbb99ddb04d24aad2bfbce02d` |
| Dark, 1920×1080 | `be66f10e0486c8d74759c24942995a15453896b901ecb0e3c3eb479d227ed732` |

The local `build/v2/stride/preview/` folder holds the live ISO, launcher,
manifest, packages, captures and logs. Verified the local copy's checksum,
SDK and all 23 archive hashes. Booted it on macOS QEMU 11.0.2 and checked
autologin, both panels, keyboard menu → new folder, document creation,
save and a second tab. The measurements use Linux QEMU on `fishbowl`.

### Integration checks

- [Workspace](../tools/test-workspace.py), dark and light: cancelled
  move restored the original frame byte for byte, coarse/fine resizing,
  Files and Editor menus, typing handoff, two tabs in one Editor process,
  background-tab review, exact saved bytes, thumbnail, image/text inspector,
  per-tab sorting and Trash restore after reopening Files. With
  `--transfers` on live media, Restore as preserved both versions;
  Esc interrupted a real 500-file copy after 131 items and the original
  final file remained readable. This is a checkpoint, not rollback.
- `test-desktop.py`, `test-afterglow.py`, `test-dock-icons.py`,
  `test-job-control.py`, `test-monitor.py`, `test-catalog.py` and
  `test-settings.py`: launcher, windows, focus, lock/resume, sign-out,
  both PTYs, copy, rename, overwrite cancellation, drag/drop, clipboard,
  history, replace and saved-byte checks. Twelve glass clients and all
  seven dock icons in both appearances. All 12 Settings pages, live
  preferences and six simulated update states. Optional app probes and
  media failure/retry/chooser checks also passed.
- `test-design.py` and Settings exercised 800×600, 1280×800, 1600×900,
  1920×1080, 1920×1200 and 2560×1440. The added `scaling-test` rules ran
  with the existing manual-login test filesystem and preview media recipe.
  Checks beyond 1280×800 cover greeter, lock/resume, Calculator, Setup
  cancellation and Settings, not the entire workflow at every size.
- `test-panel-recovery.py`: four independent shell/dock replacements
  including across lock. Disposable UEFI `test-power.py --desktop`,
  `test-desktop-accounts.py` and `test-draft-recovery.py`: install,
  reset, S5 and cold reopen, two users and return, interrupted Editor
  and Calendar checkpoints, conflict, failed save, discard and exact
  restored bytes. No interruption during a filesystem write.
- Host checks: Lumen normal and ASan/UBSan, Glyph sanitizer suite and
  before/after raster comparison, OS Glyph, shell and dock UBSan with
  and without Lorica Sans, Applications, Bastion, Files, Editor, Monitor
  and Calendar. Used `-Wno-error=unused-result` for existing ignored-write
  diagnostics on the relevant host builds. Desktop package, release,
  candidate and boot integrity tests passed.

This is still local development media. See the [work plan](v2-work-plan.md)
for unresolved qualification, including physical hardware, storage and
network devices, long sessions under pressure, ARM64 and published inputs.
The previous endurance and distribution campaigns do not qualify Stride.
