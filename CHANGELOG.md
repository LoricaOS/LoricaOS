# LoricaOS Changelog

## 2.0.0-alpha.1 — Stride source preview

- [Fetch and verify the matching sources](docs/alpha.md). No distribution
  images, signed catalog, kernel or SDK binaries accompany these tags.
- [Stride](docs/v2-stride.md) adds Files previews and Trash, multi-document
  editing, keyboard window controls and more selective repainting.
- The development kernel and userland pair adds supervised logins, storage
  and networking work. The kernel snapshot predates two audit-fix commits
  on Aegis `main`; it is not suitable for production use.
- All graphical clients use Glyph 2.0.0 and Lumen protocol 2. No mixed
  v1/v2 session or in-place upgrade is supported. The distribution lock
  still names the old packages.

## 1.7.0 — unreleased

**No-ambient-authority release. Requires Aegis v1.6.0.** The kernel no longer
gives an independent child its parent's capabilities, authentication, admin
session or bound identity, so this release moves every place that relied on
the inherited authority. Pins: `KERNEL_VERSION` and `MICROVM_KERNEL_VERSION`
are both **1.6.0**; `tools/kernel.sha256` carries the 1.6.0 asset hashes.

- **Launch:** Vigil opens `/dev/null` and shell redirections in the authorized
  parent; the child only applies `dup`/`close` and execs. Heredocs are written
  before the fork.
- **Shells:** `stsh` runs substitutions, subshells and function pipelines in a
  fresh `/bin/stsh --state-v1` interpreter that carries variables, functions,
  positional parameters and `$?` — never capability or session state. Job
  control uses `tcsetpgrp` on a persistent controlling descriptor instead of
  the legacy `SYS_SETFG` (`SYS_SETFG` remains in the kernel, unused).
- **Authentication:** text login verifies, binds, switches gid/uid and execs in
  one process, failing closed on every step. Administrative commands
  (`installer`, `gui-installer`, `useradd`, `adminpw`, `herald`,
  `lorica-update`) re-execute themselves through `/bin/login --admin-exec`,
  which verifies the separate admin credential, enters an explicit
  administrative principal and execs the allowlisted target in place (Aegis
  syscall **521**). Read-only herald commands do not prompt.
- **Optional libc:** `posix_spawn` reports pre-exec failures through shared
  memory across the suspended-parent `vfork` window instead of an error pipe a
  capability-less child cannot write, so a bad file action or missing
executable returns an error instead of hanging. Verified in-guest with 400
  spawn cycles plus the ENOENT/ENOCAP/exit-127 cases (`vforkstress`).
- **Image factory:** `/bin`, `/sbin` and `/apps` are precreated in every
  profile so each granting anchor is install-protected; a baseline account can
  no longer plant `/apps/gui-installer/gui-installer`.
- **Kernel selection:** `LOCAL_KERNEL` + `LOCAL_KERNEL_SHA256` build against
  an unpublished but checksum-verified artifact (release pins unchanged).

Known limitations:

- **SSH public-key login is not migrated.** TinySSH's un-execed helper
  subprocesses (host-key signing, PTY readiness, authorized-keys lookup) assume
  inherited authority; the source is now pinned and checksummed, but the port
  needs a separately reviewed session/identity design. `sshd` listens; do not
  rely on interactive SSH sessions.
- **Standalone recovery image** still runs its binary as `/bin/vigil` with an
  explicit disk grant and no trusted credential; its `--authorized` is a
  control-flow marker. Not migrated.
- **External components** (Bastion, Glyph, libcitadel) carry their own copies
  of the auth wrappers and need their own releases; ordinary session identity
  is unaffected, but their wrappers still ignore transition failures.
- **Desktop packages** need the signing key to assemble a verified meta-package;
  server images need nothing private.
- **Console input:** very long command lines typed by a script can lose bytes
  mid-line (the shell then waits for the rest of the line). Human-speed typing
  is unaffected; `tools/migration-servertest.py` keeps its lines short.

## 1.6.2 — 2026-08-15 (RELEASED)

**Desktop application compatibility release.** Lumen **v1.3.1** accepts and
translates the larger menu frames emitted by existing Glyph 1.2.2-era apps,
preventing their compositor connection from closing immediately after launch.
Video **v1.2.1** now opens a useful idle window when launched without a file
instead of exiting with a usage error.

- **Existing desktop apps:** legacy 8-column/16-item menus are safely clamped
  into the current 6-column/12-item wire format.
- **Video launcher:** a no-argument launch stays open and directs the user to
  select a video through Files; playback behavior with a path is unchanged.
- **Validated:** legacy Calculator and Files packages remain open through both
  direct and dock-style launches; Video remains open without a path; Lumen,
  shell, and dock stay healthy on a 16-vCPU desktop boot.

## 1.6.1 — 2026-08-15 (RELEASED)

**Bare-metal and desktop recovery release.** Aegis **v1.5.1** restores reliable
multi-core startup and prevents systems without a legacy COM1 UART from hanging
inside their first timer interrupt. Lumen **v1.3.0** restores the compositor IPC
endpoint and makes desktop-service failures visible.

- **Bare-metal SMP:** use the architectural INIT-SIPI-SIPI startup sequence and
  service incoming TLB shootdowns while the BSP waits for each AP.
- **Absent-UART handling:** reject the `0xff` line status returned by missing
  COM1 hardware and bound serial receive work per timer tick.
- **Desktop IPC:** Lumen v1.3.0 now holds the specific `IPC_BIND` authority
  required to publish `/run/lumen.sock`, restoring the desktop shell and dock;
  Glyph v1.2.3 supplies its matching panel/protocol API.
- **Error Viewer:** Vigil records failed managed services in
  `/run/vigil-errors.log`; Lumen displays those failures in a built-in viewer
  and also surfaces direct application-launch failures. The About window uses
  neutral OpenAI/Anthropic model attribution with no vendor logo.
- **Validated:** 16-CPU bare-metal server and desktop boots, Bastion autologin,
  Lumen, shell, and dock startup; a missing-shell fault injection exercises the
  new visible error path.

## 1.6.0 — 2026-08-15 (RELEASED)

**Fair scheduling and stability release.** Aegis kernel **v1.5.0** replaces
fixed-core scheduling with a shared x86-64/arm64 virtual-runtime fair scheduler,
while preserving the prior round-robin policy as the `sched=rr` boot fallback.

- **Cross-architecture fair scheduler:** equal-weight measured runtime, per-CPU
  ordered run queues, soft cache affinity, idle work stealing, scheduler policy
  selection at boot, and `/proc/scheduler` diagnostics. `sched_getaffinity`
  reports the CPUs the kernel can actually schedule.
- **SMP timer consistency:** arm64 now matches x86-64 by running global timer,
  poll, entropy, and waiter maintenance once on the boot CPU while every CPU
  retains its local preemption tick.
- **Kernel stability:** TCP transmissions snapshot connection state before
  dropping the lock, closing reusable-slot races; xHCI controller state is no
  longer shared across controllers, failed/hot-unplugged slots release their
  pages, and USB Ethernet routes doorbells to its owning controller.
- **Userspace stability:** chronos cannot block forever waiting for an SNTP
  reply; stsh closes every pipeline descriptor after a fork failure; vigil
  retries transient service-start failures and makes explicit restart recover
  services that exhausted their automatic restart budget. `vigictl` now ships
  its explicit service capability policy.
- **Validated on both architectures:** the fair default and `sched=rr` fallback
  pass the full Aegis capability/userland suites on four-CPU x86-64 and arm64
  QEMU systems, including SMP fork, blocking I/O, signals, threads, and hostile
  syscall tests.

## 1.5.0 — 2026-08-10 (RELEASED)

**Feature + hardening release.** Aegis kernel **v1.4.0** (Pi 5 native boot,
fuzzing-infra findings, red-team hardening), a first-boot account-setup flow,
herald supply-chain hardening, and a full two-architecture CI. Consolidates the
never-released 1.4.0 work. coreutils v1.1.0 (unchanged).

- **First-boot setup — "Configure LoricaOS":** fresh images now run a one-time
  configurator (admin password, hostname, first user) via vigil's first-boot
  exception, then self-delete their caps.d + binary so the setup authority does
  not persist. New account tools (`passwd`/`useradd`/`userdel`/`usermod`/
  `groupadd`) each get a least-privilege caps.d policy; `AUTH`/`POWER` are gated
  behind an authenticated admin_session. vigil closes the first-boot window on
  images that ship no configurator, so it can't be re-triggered.
- **Kernel → Aegis v1.4.0:** native Raspberry Pi 5 boot, plus the fixes from a
  memory-safety fuzzing campaign and an authorized password-less-escalation
  red-team (bounded ext2/FAT parsing, an ADMIN_AUTH capability-tier gap, and a
  kernel-enforced admin-credential read throttle). See the Aegis v1.4.0 notes.
- **herald supply-chain hardening:** verify the cached Release→Packages→package
  hash chain at *use*, not just at sync-time; reject `.`/`..` as bare package/
  exec/cap names (path-traversal via a name with no slash); fix a version-
  compare integer overflow.
- **login credential throttle moved into the kernel:** the brute-force pacing of
  admin-credential reads is now enforced by the kernel VFS gate; login drops its
  old inert userland flock.
- **arm64 desktop at 1:1 parity with x86,** enforced by a CI gate against
  `tools/components.list`, with a native Pi 5 kernel image built in CI.
- **CI (both repos green):** x86 desktop/server ISOs, arm64 desktop/server
  rootfs, and the RPi5-native kernel image all build on every push; releases
  attach the signed ISOs.
- **Security — herald signing key rotated:** the prior production key was
  unavailable, so v1.5.0 is signed by a freshly generated key whose public trust
  anchor is committed. Older images must update herald's anchor to install
  packages signed by the new key.
- **Branding:** LoricaOS across source headers, HTTP User-Agent, shell banner,
  and version strings; `/etc/lorica-version` exposes the real release.

## 1.2.2 — 2026-07-12 (RELEASED)

**Security & robustness point release.** Aegis kernel v1.2.2 + coreutils v1.1.0
(unchanged). A second authorized red-team/audit pass against the shipped 1.2.1
image found and fixed kernel- and userland-level issues; no new features.

- **Kernel (Aegis v1.2.2):** closed an SMP TOCTOU that let a concurrent symlink
  swap race the write-open of a trusted binary (e.g. `/bin/login`); pinned the
  backing object across every blocking socket/pipe/pty I/O op so a concurrent
  `close()` on a shared fd can't trigger a use-after-free; dropped
  `CAP_KIND_PROC_READ` from the baseline grant (cross-PID `/proc` snooping now
  needs an explicit capability); replaced the single-global vfork freeze with a
  proper per-tgid set (SMP address-space safety); RST + reclaim completed-but-
  unaccepted TCP connections instead of leaking the conn table; and bounded an
  ext2 dirent read against a crafted image. See the Aegis v1.2.2 notes.
- **login `-elevate` brute-force throttle:** the admin-elevation path (the sole
  gate for admin authority) was unthrottled — any unprivileged process could
  `fork`/`exec` `login -elevate` in a loop feeding password guesses. Now a
  mandatory per-failure delay, held under a serializing lock, paces it to one
  guess per interval regardless of parallelism.
- **tinysshd least-privilege:** removed `CAP_KIND_AUTH` from the pubkey-only SSH
  daemon (it never reads `/etc/shadow`), so a pre-auth compromise of the most-
  exposed remote service no longer reaches the shadow hashes / admin credential.
- **chronos SNTP hardening:** validate the response source, mode, and a random
  origin-timestamp echo before setting the clock (was accepting any datagram).
- **herald anti-rollback:** refuse downgrading an installed package (defends the
  MITM replay-an-old-signed-release attack over the unauthenticated transport).
- **auth/credentials:** `/etc/shadow` lookup no longer truncates past ~19
  accounts (bounded whole-file buffer → line-by-line scan); salt generation
  fails closed instead of emitting a predictable all-zero salt.

## 1.2.1 — 2026-07-12 (RELEASED)

**Security & robustness point release.** Aegis kernel v1.2.1 + coreutils v1.1.0
(unchanged). Four red-team rounds against the shipped 1.2.0 image found and fixed
real bugs; the remote network RX stack held up under direct fuzzing.

- **Password-less admin escalation — 5 holes closed (Aegis v1.2.1):** the
  `aegisctl`/`sys_adminconf` confused deputy (gated on `POWER`+uid instead of an
  admin session); ext2 DAC granting the cosmetic uid-0 session owner-write over
  `/etc/passwd`/`/etc/group`; mutators (`rename`/`link`/`chmod`/…) bypassing the
  `/etc/shadow`+`/etc/aegis/admin` AUTH gate; **parent-directory shadowing** (an
  unprivileged `rename("/etc",…)` could swap the whole protected subtree for
  attacker inodes) — now every ancestor of a protected path is immutable without
  install authority; and `fchmod`/`fchown` skipping the sensitive-inode gate.
- **Kernel freeze fix (Aegis v1.2.1):** an unprivileged `mmap`+`fork` of a large
  map froze the whole kernel — the per-frame COW refcount was a fixed 65536-slot
  hash that went O(n²) and panicked when full, walked with interrupts off. Replaced
  with a dense O(1) per-frame refcount; large-memory COW `fork` now works.
- **Network hardening (Aegis v1.2.1):** SYN-backlog cap scoped per-listener (was
  global — one flooded port could starve every service); half-open connection
  `sock_id` initialized (spurious slot-0 wake); `sshd` child-count race that could
  wedge `accept()`.

## 1.2.0 — 2026-07-11 (RELEASED)

**"Runs your scripts."** Aegis kernel v1.2.0 + coreutils v1.1.0. Desktop + server
ISOs published (github.com/LoricaOS/LoricaOS/releases/tag/v1.2.0).

- **Kernel (Aegis v1.2.0):** `#!` shebang exec, hard links, `utimensat` + real ext2
  inode timestamps (were always 0 → broke `make`/`git` incremental + `ls -l`),
  `pwrite64` + OFD locks, `dup3`, relative-path exec (`./script`, `./configure`),
  stat returns real times + link count.
- **Hardening:** refuse admin-gated caps at the SERVICE tier; close SCM_RIGHTS /
  fd-inheritance authority-laundering; close the install-protected-tree TOCTOU
  (atomic check in the ext2 mutators).
- **Audit sweep (6-agent):** ext2 alloc_block OOB, mmap AUTH bypass, MAP_FIXED
  shared-frame free, USB-eth DMA clamp, HDA loop hang, PCI BAR UB, arm64
  symlinkat, memfd/pipe SMP use-after-free, futex address-space key.
- **Userland:** `sed`, `less`, `chmod` symbolic modes (coreutils v1.1.0); `stsh`
  heredocs (`<<`, `<<-`).

## 1.1.0 — UNRELEASED (running)

> **Status: not released.** The Claude Fable 5 security review is **done**
> (2026-07-02) — it found no security regressions across the elevation
> boundary, the memfd COW-on-fork fix, or the perf fast paths; the one real
> bug it surfaced (the NVMe low-MDTS regression below) is fixed. What remains
> before shipping is the mechanical publish sequence (version bumps + releases,
> see "Pending" at the bottom). This file is the running record of every
> 1.0.0 → 1.1.0 change; keep appending as work lands.
>
> 1.1.0 started as a GUI/userland depth pass across the Lumen ecosystem
> (compositor, toolkit, apps, packaging). As of 2026-07-01 it ALSO carries a
> new Aegis **kernel** artifact: the global performance pass (see the
> "Performance pass" section below).

### Highlights
- The dock is a real taskbar: window minimize, running/minimized indicators,
  click-to-restore, and macOS-style app-icon + running-dot entries.
- Live window resize everywhere it makes sense: maximize + snap tiling, several
  apps made resizable.
- Deeper apps: a scientific/programmer **Calculator**, a themable **Terminal**
  with live prefs, a **Tunes** music-player redesign, an **Image Viewer** that
  pages through folders and rotates.
- Every app now has a real icon; package apps ship their own.
- **Accounts & sessions**: add users on a running system with `useradd` (home
  created automatically), and the graphical session now opens terminals in your
  home directory instead of `/`.
- **x86 boots via the Limine protocol** now (the kernel's primary path), not the
  legacy multiboot2 fallback.
- **Fixed a rare whole-system freeze** on multicore machines under heavy desktop
  use (an SMP TLB-shootdown deadlock in the AF_UNIX socket path).
- **Global performance pass** (kernel + compositor + installer + boot): NVMe
  moves 128 KiB per command instead of 4 KiB, sequential file reads issue ~16x
  fewer device commands, mmap faults read ahead 16 pages, TCP sends full-size
  segments, app frames no longer repaint the whole desktop, the idle desktop
  no longer wakes 60x/sec, and installs issue ~16x fewer I/O round-trips.
- **FFmpeg ported** as the media engine (toward a native video player): a
  trimmed static build (H.264/HEVC/VP9 + AAC/MP3/…, mp4/mkv/avi) that demuxes
  and thread-decodes H.264 on Aegis, verified bit-exact against the same
  decode on Linux. `make ffsmoke-test` is a permanent boot-and-decode gate.

### Media engine (FFmpeg port)
- `tools/fetch-ffmpeg.sh` + `tools/build-ffmpeg.sh`: FFmpeg 6.1.2 as trimmed
  static libs (avformat/avcodec/swscale/swresample), decode-only, x86 SIMD +
  pthreads on. Cross-parametrized (CC/ARCH/SUFFIX) for the arm64 port later.
- `user/bin/ffsmoke` (+ vigil `ffsmoke` service, `make ffsmoke-iso` /
  `ffsmoke-test`): one boot exercises both stages — demux → threaded H.264
  decode → swscale to RGB (verified on a 1080p clip), and decode AAC →
  swresample → `/dev/audio` while sampling the A/V playback clock.
- **A/V playback clock (kernel + libaudio).** `sys_audio_position` (syscall
  505) reports the milliseconds of audio actually played on `/dev/audio`
  (LPIB-derived — what's audible, not merely buffered), the master clock a
  video player syncs frames to. libaudio gains a streaming interface
  (`audio_stream_open`/`write`/`position_ms`/`close`) for callers that decode
  and resample themselves.

### Compositor & window management (lumen)
- Window **minimize** + push the live window list to the dock (taskbar protocol).
- Live window **resize** — maximize + snap tiling.
- Clamp windows below the top bar; add an always-on-top layer.
- Wallpapers: load png/jpg/bmp (not just `.raw`); Settings picker switches the
  backdrop live.
- Use the shared `glyph_cursor`; fix the deformed arrow-tail geometry.

### Toolkit (glyph)
- Dock **window-list protocol** + window `minimize`/`gid` fields.
- Window resize protocol (`RESIZE_BUFFER` + `apply_resize`) and
  `LUMEN_WIN_FLAG_ONTOP` / always-on-top flag.
- **Layout geometry module** — `inset` / `grid_cell` / `cut_*` helpers so apps
  stop hardcoding pixel coords.
- `glyph_term`: color schemes, cursor styles, resize/reflow, terminal prefs.
- Shared save-under **arrow cursor** module (`glyph_cursor`).
- Icon policy: glyph keeps procedural icons only for the **core desktop
  launchers**; package apps ship their own `icon.png` (see App icons below).
- Build: auto-generate header dependencies (`-MMD -MP`); relink on toolkit change.

### Dock (citadel-dock)
- Task area shows running/minimized windows with restore-on-click.
- Open windows render as the **app icon + a running dot** (accent = focused,
  dimmed = minimized) — replacing the title-text pills.

### Applications
- **Calculator** — Basic / Scientific / Programmer modes; buttons laid out via
  the glyph layout helpers. *(VERSION already 1.1.0.)*
- **Terminal** — live color/cursor/font/scrollback prefs; resizable window.
- **Editor** — resizable window + reflow to live size (maximize + snap).
- **System Monitor** — resizable window (maximize + snap).
- **File Manager** — resizable window; toolbar laid out via glyph `cut_*` helpers.
- **Settings** — new Terminal pane.
- **Tunes** — redesigned as a proper music-player card: vinyl album art, seek bar
  with knob + elapsed/total, round restart / play-stop transport. Honest UI (no
  fake pause/seek/playlist — libaudio has only play + stop).
- **Image Viewer** — page through the opened image's folder (←/→, Space/Bksp,
  `[i/n]` counter); rotate 90° CW/CCW (`r`/`R`); zoom/pan unchanged.

### App icons (packaging)
- Nine package apps now ship their own icon in the bundle at `/apps/<id>/icon.png`
  (glyph prefers it over procedural art, black keyed out for transparency):
  **2048, snake, minesweeper, calendar, netman, sysmon, imageviewer, tunes, run**.
- The artwork itself: calendar (page + rings), network signal bars, sysmon bar
  chart, framed photo, music note, play triangle, 2048 tile grid, snake body, and
  a spiked minesweeper mine. These live in the packages, **not** in the toolkit,
  so the OS doesn't carry art for apps that may not be installed.

### Admin password management (2026-07-02)
- **Both installers can now set a SEPARATE admin password** during install.
  The CLI installer prompts for it after the account password (Enter keeps
  the sudo-style default of the account password); the GUI installer's User
  screen gained "Admin password (blank = account password)" + confirm fields,
  and the Confirm screen summarizes which mode was chosen.
- **New `adminpw` tool** — change the admin-elevation credential on an
  installed (or live) system. Verifies the CURRENT admin password through
  `login -elevate` (which also elevates the session), then rewrites
  `/etc/aegis/admin` with the new SHA-512 crypt hash. Its caps.d policy is
  admin-tier `AUTH INSTALL`: AUTH because the kernel gates any open of the
  credential file (shadow-grade), INSTALL because the file is
  install-protected. No new kernel surface.
- libinstall: `install_write_credentials` / `install_run_all` take an
  `admin_hash` (NULL/"" = account hash, unchanged behavior).
- Verified end-to-end in QEMU: installed with a separate admin password;
  on the installed disk the account password does NOT elevate and the admin
  one does; `adminpw` rotated the credential; the old admin password is
  rejected and the new one elevates.

### Installer fixes (2026-07-02 — bare-metal testing)
- **GUI installer no longer freezes at the admin-password step.** Root cause
  was a pre-existing kernel bug (present since 1.0.0): a process that `fork()`s
  while holding a `MAP_SHARED` memfd (its Lumen window buffer) had that mapping
  silently COW-broken — the installer's `login -elevate` fork made every frame
  it drew afterward land in a private copy the compositor never saw, so the
  window stuck on the welcome screen (read as a system hang). Fixed in the
  kernel with a distinct `VMM_FLAG_SHARED_OWNED` PTE flag so fork inherits
  refcounted shared frames as-is instead of copying them.
- **CLI installer "ERROR: write /etc/passwd failed" fixed.** The installer had
  `DISK_ADMIN` but not `INSTALL`, and `/etc/aegis/admin` is an install-protected
  path — writing the admin credential hit EPERM. Both installer cap policies now
  include `INSTALL`.
- **CLI installer skips the admin prompt when already elevated** (launched from
  a red `[admin]` shell) — probes disk access first and only runs
  `login -elevate` if needed.
- Kernel now logs `[SIGNAL] pid=N <exe> killed by signal S` on abnormal
  termination (silent kills were undiagnosable).
- Verified end-to-end on CT117: both installers complete a real NVMe write and
  the installed disk boots to the greeter/login under OVMF.

### Security review follow-ups (2026-07-02 — Fable 5)
- **NVMe install fixed on low-MDTS controllers (kernel, aegis `3819f8b`).** The
  performance pass raised whole-disk copies and ext2 run reads to 64 KiB
  transfers, but the driver rejects any command over the controller's MDTS
  limit. On a controller whose MDTS clamps below 64 KiB (or the single-page
  bounce fallback), the install died with `EIO` — a regression from the perf
  pass (the old 4 KiB transfers always fit). `nvme_blkdev_read/write` now split
  large transfers into per-command chunks internally, so no block caller needs
  to know MDTS. Fails safe either way (clean error, never corruption).
- **Installers now zero password buffers.** The CLI and GUI installers left
  plaintext account/admin passwords on the stack / in wizard state after use;
  both now wipe them once hashed/consumed (matching `adminpw`). Low severity —
  single-user install-time tools with no exfiltration path — but tidied for a
  security-branded release.

### Kernel: fd access-mode enforcement (2026-07-04 — found by the FFmpeg port)
- **`sys_write` now enforces the fd's access mode (aegis).** A read-only fd
  on a regular file was writable — the mode was checked only at `open()`
  (capability-gated) and never at the write. Surfaced when a service's media
  file, opened O_RDONLY, landed on the freed stdout fd and got overwritten by
  a stdio flush. `sys_read`/`readv`/`pread64` reject O_WRONLY fds and
  `sys_write`/`writev` reject O_RDONLY fds (`VFS_O_ACCMODE`); every
  fd-creation site sets an honest mode (pipe ends, sockets, memfds, init's
  0/1/2). No ambient authority: an fd carries exactly the direction it was
  opened with. Fails closed (`EBADF`).
- **vigil reopens stdout to `/dev/null`** instead of `close(1)` in quiet mode,
  so a service's next `open()` can't inherit fd 1 (defense in depth alongside
  the kernel fix).

### Stability (2026-07-02 — graphical soak)
- **Fixed a whole-system SMP deadlock under desktop load (kernel, aegis
  `bfc21fe`).** `unix_socket.c` freed socket ring buffers with `kva_free_pages`
  — which the performance pass made issue a synchronous cross-CPU TLB shootdown
  — *while holding `unix_lock` with interrupts disabled*. On a multicore
  machine this deadlocks: the freeing CPU spins (IRQs off) waiting for every
  core to ACK the shootdown IPI, while another core spins for `unix_lock` in
  `unix_sock_read` (also IRQs off) and so can never ACK it. The whole machine
  wedges — no panic, no log. It needs several cores **plus** the compositor's
  AF_UNIX client churn **plus** concurrent address-space frees to trigger, so
  it was invisible to single-CPU tests and only bit multicore bare metal under
  GUI load. Found and fixed via a new graphical **soak harness** (`stresstest`
  + a `soak` ISO: 12 GB, 4 CPUs, 10 min of GUI-app/memfd/fork/socket churn),
  which reproduced it deterministically (hard hang <10s) and then ran clean for
  the full 10 minutes with the fix. All four ring-free sites now drop
  `unix_lock` before freeing.

### Boot protocol & user accounts (2026-07-02 — bare-metal testing)
- **x86 now boots via the Limine protocol** (`tools/gen-limine-conf.sh`:
  `protocol: multiboot2` → `protocol: limine` on every entry). The kernel
  switched its primary boot path to the Limine protocol, and its own smoke ISOs
  use it, but the OS boot config had never been updated — so bare metal was
  still entering through the legacy 32-bit multiboot2 header. The OS now boots
  on the kernel's primary, tested path (modules + framebuffer come through the
  Limine requests). The multiboot2 header stays as the microvm/GRUB fallback.
  Unblocks the higher-half direct map (HHDM) the kernel already requests.
- **Graphical sessions start in the user's home.** The Bastion greeter set
  `$HOME` but never `chdir`'d to it (unlike the text-console `login`), so the
  whole GUI session — and every terminal Lumen launched — inherited init's cwd
  of `/`. Bastion now `chdir`s to the authenticated user's home, so terminals
  and file pickers open in `$HOME`.
- **New `/bin/useradd`** — create additional login accounts on a running
  system: `useradd [-m|-M] [-s <shell>] <username>`. Assigns the next free uid
  at/above 1000 in a private group, prompts for a password (crypt SHA-512),
  appends `/etc/passwd`/`/etc/shadow`/`/etc/group`, and creates the home by
  default. Being a privileged action with no ambient root, it first demands the
  admin credential via `login -elevate` (the caps it needs — `AUTH` to write
  shadow, `SETUID` to chown the home — are granted to any authenticated
  session, so the elevation check is the real gate). caps.d: `admin AUTH SETUID`.
- **Home directory always created with the account.** Home creation is now one
  shared `install_make_home()` in libinstall, used by both the installer (the
  primary uid-0 user) and `useradd` — so any account creation makes its home.

### Beautification pass (2026-07-02 — glyph + lumen + apps)
- **Anti-aliased rendering primitives** (glyph): filled circles, rounded-rect
  fills, translucent rounded rects, and rounded outlines now draw with
  per-pixel edge coverage — every button, card, pill, toggle and highlight in
  the OS loses its jagged corners at once. `draw_rounded_outline` also went
  from O(w·h) to O(perimeter).
- **Traffic lights redrawn** — new shared `draw_traffic_light()` widget: smooth
  AA circles with a darker rim, and engraved ×/−/zoom symbols on the focused
  window (the old ones were rough Bresenham circles with a text "x").
- **Window shadows reworked** — the 5-layer stacked shadow (visible banding)
  is now a per-pixel penumbra falling off quadratically with distance to the
  window, with naturally rounded corners. Cheaper as well: only the visible
  ring outside the window body is computed.
- **Theme recolor: "obsidian".** The dark palette moved from blue-slate to
  near-black neutrals with a violet undertone; the default accent is now
  indigo (accent picker unchanged — blue is still available). Compositor
  frost tints retuned to match. Light palette and the traffic-light/status
  colors untouched.
- **Applications menu**: keyboard selection is an accent-tinted pill with a
  1px accent ring instead of a flat white wash; hover is subtler.
- **Greeter cleaned up (bastion)**: the v1 disclaimer and the network-status
  line are gone (the warning lives in About and the terminal banner; the net
  line is now diagnostics-only under `greeter_diag`, like the input counters).
  Desktop-gradient background, alpha-blended logo, rounded input wells with an
  accent focus ring + caret, rounded button with centered text.
- **Topbar context menu**: accent rounded hover pill with on-accent text, and
  the rounded corners now restore the real wallpaper instead of stamping flat
  theme-color pixels (visible dots on photo wallpapers).
- All 16 desktop components rebuilt against the new toolkit and re-pinned in
  the component lockfile (`lumen-calculator` pin corrected to its 1.1.0
  artifact — the list still pointed at the stale 1.0.0 package).

### Performance pass (2026-07-01 — kernel + OS)

**Kernel — storage (aegis commit `fe028c4`).** The three storage changes
compound: an mmap fault used to mean one trap + one 4 KiB ext2 read + one
4 KiB NVMe command *per page*; it now means 1/16th the traps, each satisfied
by one large read that reaches the device as one command.
- **NVMe multi-page PRP transfers** — the driver had a single 4 KiB bounce
  page and rejected anything larger, so a 128 KiB read was 32 fully
  serialized submit+busy-poll round-trips. The bounce is now a 32-page
  (128 KiB) set described to the controller via a PRP list, clamped to the
  controller's advertised MDTS; the failed-command quarantine reallocates the
  whole set. The blkdev syscall bounce grew 4 KiB → 64 KiB to match.
- **ext2 contiguous-run reads** — `ext2_read` batches runs of blocks that are
  consecutive on disk and *not in the block cache* into ONE direct device
  read into the caller's buffer (cached/dirty blocks stay authoritative; bulk
  data no longer evicts the hot indirect/bitmap blocks from the 16-slot
  cache). Measured with the in-kernel perfbench: the read pass over a 464-
  block file dropped from ~1 device read per block to **30 device commands**,
  content VERIFY OK.
- **mmap fault readahead** — file-backed faults cluster-populate up to 16
  pages through one generation-validated ext2 read (per-CPU fault buffer
  grew to 16 pages). Sequential mmap reads take ~1/16th the page faults and
  device commands — this was the known ext2/mmap perf wall (Lantern/ports).

**Kernel — everything else (same commit).**
- **TCP send MSS** — we advertised MSS 1460 but chunked our own sends to the
  RFC-879 default 536. The peer's MSS option is now parsed from its SYN and
  outbound data segments to it (1460 typical, clamped, 536 only when the peer
  offers none): ~3x fewer packets/checksums for uploads and served responses.
- **Batched TLB shootdown** — freeing N kernel pages used to broadcast one
  shootdown IPI (+ ack spin) per page; `kva_free_pages`/`kva_unmap_keep_frames`
  now clear all PTEs and issue ONE ranged shootdown (task teardown alone was
  ~14 IPI rounds per exit).
- **FPU context-switch skip** — XSAVE/XRSTOR of the 1 KiB FPU area ran on
  every switch; it is now skipped for kernel tasks on both the save and
  restore side (kernel is -mno-sse and never owns live FPU state).
- **Word-wide copies** — `kmemcpy`/`kmemset`/`kmemcmp` (byte loops used at
  ~70 call sites across net/fs/drivers) and the arm64 user-copy path
  (`uaccess.S`, byte-at-a-time on EVERY syscall transfer) now move 8 bytes
  per iteration; the arm64 word ops carry exception-table entries like the
  byte ops did.
- **Write staging** — `sys_write`/`sys_writev` staged user data in 256-byte
  chunks (a 4 KiB write = 16 `ops->write` calls, each redoing fd cache
  lookups); staging is now one page.

**Compositor (lumen `d7dcb98`).**
- **Client frames stopped defeating damage tracking** — `handle_damage` set
  `full_redraw` on EVERY client frame, so each terminal keystroke / sysmon
  tick refilled the wallpaper and re-blurred every frosted window. Only the
  first present (window reveal) forces a full recomposite now; routine frames
  ride the existing dirty-rect path and reuse every other window's cached
  blur. This was the single biggest lever in the graphical stack.
- **Event-driven idle loop** — the main loop woke 60x/sec (read/waitpid/poll
  syscalls + 16 ms nanosleep) even on an idle desktop. It now blocks in
  `poll()` on stdin, the mouse, the server socket, every client fd (new
  `lumen_server_collect_fds()`), and every PTY master, with a 250 ms cap for
  the clock/prefs check: idle wakeups 60/s → 4/s, and input wakes the loop
  instantly instead of mid-sleep. The once-a-second clock/prefs refresh is
  keyed to wall-clock seconds instead of an iteration count.
- **Installer:** 64 KiB transfer chunks (was 4 KiB) through the enlarged
  kernel blkdev bounce — the 4-pass copy+verify install issues ~16x fewer
  syscall→NVMe round-trips.
- **Boot:** vigil now honors an optional per-service `cmdline` token file and
  skips gated services without spawning them — the 8 stress/diagnostic
  services (smpstress, futexstress, mmfaultstress, vforkstress, forkbench,
  perfbench-ipc, dltest, selftest) no longer cost a fork+exec+ELF-load each
  on every production boot (they self-gated to a no-op before). vigil also
  reaps crashed services immediately (SIGCHLD wakes the supervisor) instead
  of up to 1 s late.
- **Slimming:** startup.mp3 + sample.bmp moved to the desktop skeleton
  (server image drops ~150 KB); unused OpenType font removed from the
  repo (only the .ttf was ever packaged).
- Gates: ostest (desktop→greeter), servertest, selftest (CAPTEST 10/10 —
  proving the cmdline gate still fires with the token present), x86+arm64
  kernel suites, perfbench VERIFY.
- Deferred (surveyed, not built): HHDM physical direct-map for the VMM (the
  remaining structural win — removes the locked map-window + invlpg pairs
  from every fault/fork; big vmm.c rewrite), ext2 dentry/name cache, e1000
  RX IRQ (virtio-net already has one), scoping full_redraw out of window
  raise/open-anim paths.

---

### Pending before release
- [x] **Claude Fable 5 code review** — security pass DONE (2026-07-02); no
      regressions found. Fixes folded in: NVMe low-MDTS chunking + installer
      password zeroing (see "Security review follow-ups" above).
- [ ] Bump **glyph → 1.1.0** and cut its toolkit release.
- [ ] Bump `GLYPH_VERSION → 1.1.0` on components that use new glyph APIs:
      citadel-dock, lumen-calculator, lumen-filemanager, lumen-editor,
      lumen-sysmon, lumen-terminal. *(applications-menu does NOT need it — it
      gets the new icons via each package's `icon.png`, a runtime file, not an
      API.)*
- [ ] Bump `VERSION → 1.1.0` on the deepened components (calculator done).
      Icon-only packages (2048/snake/minesweeper/calendar/netman/run) can go
      1.0.1 or fold into 1.1.0 — decide at publish.
- [ ] Re-cut + publish the herald `.hpkg`s to Chancery (green-light gated;
      scrub the signing key after).
- [ ] **Publish the new Aegis kernel release** (perf pass `fe028c4` + memfd
      fork fix `23f2f35` + NVMe low-MDTS fix `3819f8b` + AF_UNIX SMP
      deadlock fix `bfc21fe`) and bump `KERNEL_VERSION` — fetch-kernel.sh still pins the pre-pass 1.0.0
      artifact; until the release is cut, builds only get the new kernel via
      the local vendor/ cache.
