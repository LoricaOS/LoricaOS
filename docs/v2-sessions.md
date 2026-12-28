# 14.3 · Sessions, ownership and recovery

[Roadmap](v2-roadmap.md) · [Assignments and prerequisites](v2-work-plan.md#wave-1) ·
[Pass log](v2-passes.md#143--session-controls)

**14.3A5: a child wait is not a session boundary.** The matched development
pair uses [Aegis login scopes](#kernel-login-scopes) to cancel and account
for work after adoption. The [Wave 3 control](v2-passes.md#143-wave-3)
still reproduces the delayed write after a new desktop starts. Do not mix
its kernel, Vigil or display pair with the [new inputs](v2-passes.md#143-login-scopes).

## Console regression

**14.3A1.** Two diskless x86-64 server boots, QEMU 11.0.2, `q35`, two vCPUs,
1536 MiB, no NIC. Each time the public live account could start six shells
and run `vigictl status`. The `getty` rows read `Running` with restart
counts **0, 1, 2, 3, 4, 5**, and `-` for last failure. With `exit` there
was no seventh `login:` within 10 s; with `exit 0` there was none within
15 s. The emulator still reported running; neither serial log showed a panic.
`Exhausted` is the outcome predicted by the source, not a seventh status
query from a shell that could no longer start.

| Path | What the **14.2J control** does | Why the result differs |
| --- | --- | --- |
| Console | The [getty service](../rootfs/etc/vigil/services/getty/run) runs `/bin/login`. [Login](../user/bin/login/main.c) establishes identity and `execve`s the shell. | Vigil sees the shell's exit as the end of the supervised process. One initial launch plus [five restarts](../rootfs/etc/vigil/services/getty/policy) gives six sessions. |
| Desktop | `bastion/src/main.c` → `spawn_lumen()` forks and execs Lumen. `session()` waits for that child. After a normal exit Bastion prompts again without repeating autologin. | Restarting the compositor for a login is not normally restarting the supervised greeter. Seven sign-outs, fresh greeter and Lumen/shell/dock readiness, then a Calculator connection were observed on one live desktop boot. |

To repeat the graphical control on the **autologin development image**:
wait for Lumen, shell and dock, dismiss Welcome, request sign-out with
Ctrl+Alt+Q and confirm with Tab, Enter. Require fresh `signed out`,
`session ended` and `greeter ready` markers, then sign in to the live
account again. Require **all three** new readiness markers since that
greeter, in any order. Repeat seven times and launch Calculator via Run.
The [existing desktop test](../tools/test-desktop.py) also checks cancellation
and lock; its single re-entry is not the seven-cycle experiment.

### Reproduction

Run from LoricaOS with Python 3.11+ (assertions on) and `qemu-system-x86_64`.
These commands use the preserved development pair, not release media:

```sh
d=build/v2/routed/candidate
(cd "$d" && shasum -a 256 -c SHA256SUMS)
python3 -B tools/test-console-logins.py "$d/server.iso" --exits 0
python3 -B tools/test-console-logins.py "$d/server.iso" --exits 2
python3 -B tools/test-job-control.py "$d/server.iso"
python3 -B tools/test-job-control.py "$d/desktop.iso" --desktop
python3 -B tools/test-desktop.py "$d/desktop.iso" --documents

# Known failure on 14.2J. Do not invert the result in a regression suite.
python3 -B tools/test-console-logins.py "$d/server.iso"
```

The [console test](../tools/test-console-logins.py) requires a new login
prompt, shell readiness, a running getty row, successful `vigictl status`
completion and a new shell prompt. A carriage-return redraw while typing
is not output. `--captures DIR` saves a separate serial log per run.
Zero exits checks initial login only. Two exits must reach a third working
shell. The default test must reach a thirteenth. It deliberately does
**not** prescribe a future restart counter value. The [job-control
checks](../tools/job_control.py) exercise foreground interruption and
recovery, not session cleanup.

### Foreground witnesses

The test must interrupt the **conditional foreground job**, not `test`, a
command substitution or an old job. The driver captures the serial offset
immediately before Enter, excluding events from the seconds spent typing.
[The driver](../tools/job_control.py) uses:

- **Console:** a noninteractive `stsh` stage prints `ready $$` on a
  separate line and blocks on a built-in `read`. In a pipeline `cat`
  must pass the line through. Require the same `/bin/stsh` PID to die
  by exactly signal 2 after Ctrl+C. No second exec races the marker.
- **Disposable trace boots:** detect the `proc_trace` token in the actual
  `[CMDLINE]` record. Wait for a new `/bin/sleep` exec, and a `cat` exec
  with the same parent for pipelines. An ambiguous, already exited or
  missing witness fails; don't send Ctrl+C after a timeout. The trace
  records image selection, not completion of ELF loading or terminal
  transfer. The matching fresh SIGINT and the next shell status check are
  still required. Don't enable process logs in distribution boot entries.
- **Measured endurance visits:** use the existing disposable Vigil scans.
  After Enter on the background command, wait for a single `sleep` PID.
  Only then type the full conditional foreground command. After its Enter,
  require a scan containing that same sleeper and exactly one newer one,
  in either order, before sending Ctrl+C. Require SIGINT for that newer
  PID. Allow four seconds per observation; no interrupt on timeout or
  ambiguous PIDs. The separate job file and logout cancellation checks
  still apply. A monitor diagnostic fails the input step; a successful
  `sendkey` alone is not evidence that Terminal received the character.
- **Ordinary graphical PTYs:** their output isn't on serial. Without a
  trace or a measured job pair these retain the bounded startup allowance
  and require a new sleep SIGINT after the key. There is no pre-interrupt
  PID evidence here.
  Never send a second interrupt or retry a password to make a test pass.

## Vigil policy

**14.6A → 14.3A2.** In 14.2J, Vigil charged the restart allowance for
**every** active respawn service that exited, regardless of diagnostics. The
[shell's `exit` builtin](../user/bin/stsh/run.c) can return the last command's
status, so a nonzero status alone is not proof of failed startup, either.

| 14.2J development service definitions | Selection | Policy |
| --- | --- | --- |
| `getty` | Text | Respawn, five restarts |
| `bastion`, `lumen-shell`, `citadel-dock` | Graphical | Respawn, five restarts |
| `dhcp`, `sshd` | Both | Respawn; `dhcp` takes the default limit |
| `chronos` | Both | One-shot |
| `lumen-probe` | Graphical development definition | One-shot; not a required production client |

**Wave 2 implementation.** [Vigil](../user/bin/vigil/main.c) still defaults
to `respawn` and five retries. `restarts` counts scheduled automatic
replacements; `retries` measures the allowance consumed. A completed
session resets only `retries`. Explicit restart or start of an inactive
service resets both, not the last error or eligibility for boot autologin.
The five-column status format is unchanged.

- `console` is valid only with `/bin/login`. The [getty policy](../rootfs/etc/vigil/services/getty/policy)
  and built-in fallback use it. The parent prepares a private pipe; the
  child maps the writer to [fd 3](../user/lib/console_session.h). Login
  verifies the account and switches identity in place. Only interactive
  [stsh](../user/bin/stsh/main.c) or the [fallback shell](../user/bin/shell/main.c)
  acknowledges **after exec** and closes the writer before user commands.
  Vigil checks once, nonblocking, on the matching wait. Any normal status
  after that byte counts as turnover. Signals, missing readiness (even
  status 0) and failed launches consume retries. A custom `useradd -s`
  executable gets neither the argument nor an inherited writer; its exit
  cannot be credited as a verified session. Use a shipped shell for this
  guarantee. The notification grants no capabilities.
- `greeter` is valid only with `/bin/bastion`. Each launch owns one
  graphical login, including locks. Vigil passes `--boot` on the first
  launch and `--manual` thereafter, including crash and administrative
  restarts. Bastion waits for Lumen and succeeds only on clean sign-out.
  Each new greeter starts under the service identity.
- `respawn` still charges every automatic retry, including clean, immediate
  exits. Completed one-shots do not restart. Pre-child failures are bounded
  too. One launch pass handles scheduled retries and commands, never during
  shutdown. A one-second monotonic minimum between session starts prevents
  an instant-exit loop without delaying ordinary long-lived sessions.
  Wave 2 deferred launch failures and unexpected greeter loss by one second.

**Wave 3 · 14.6C.** Failures now schedule a retry after **1, 2, 4, 8, 8…**
monotonic seconds, including failures before `fork`. These are minimum
delays, not exact wake times. At least 60 seconds between starting and
observing the exit of a `respawn` service resets its consecutive budget,
not its history. A long login prompt isn't successful turnover. Explicit
start/restart clears the old deadline. The one-second minimum for clean
turnover is measured from launch, not logout. No changes to service
dependencies, general readiness, health checks or status format.

| Policy case | Required observation (see pass log for actual coverage) |
| --- | --- |
| Normal logout, then logout after a failed command | Established interactive sessions both return to login; neither spends a failure retry. |
| Failed exec or signal during startup | No completed session. Record the reason and charge a failed attempt. |
| Immediate status 0 without establishing a session | No unlimited loop merely because the code was zero. |
| Six consecutive broken starts with five retries | Six launches in total, then `Exhausted`. Supervisor ticks alone cannot start a seventh. |
| Stop, start, restart | Expected stop does not respawn. Explicit start after exhaustion resets the budget. Restart produces one replacement after the old instance exits. |
| Successful and failed one-shots | `Completed` and `Failed` respectively, no automatic restart. |
| Fork failed before there was a child | No fictitious PID or child exit; bound retry rate and report the failed launch. |
| Missing, malformed or filtered definition | Test defaults separately from malformed values. Reject invalid limits explicitly; excluded services must not run. |
| Stale status or failed publication | Preserve the previous complete snapshot, report staleness and recover publication. A previous failure is not a current health result. |

The [launch fixture](../tools/vigil-launch-test.c) exercises the production
state transitions and real host pipes with mocked process operations.
The [diagnostics fixture](../tools/vigil-diagnostics-test.c) checks previous
snapshot preservation. Freshness reporting is **14.6F**.

## Installed accounts

**14.3B1.** [`tools/session_accounts.py`](../tools/session_accounts.py) uses
the [installer harness](../tools/test-installer.py) to create a private
192 MiB VirtIO disk, install plaintext ext2 and boot it without the ISO.
It creates `river` through Setup and `reed` through the guest's normal
`useradd` and administrator prompt. They are disposable test identities.
The script takes no target disk, real user account or user-supplied password.

```sh
python3 -B tools/session_accounts.py --host-check
python3 -B tools/session_accounts.py build/v2/routed/candidate/server.iso \
  --code "$CODE" --vars "$VARS"
```

Use a matching x86-64 UEFI code and variables pair, with `e2fsck` and
`debugfs` on `PATH`. Firmware files are copied, not edited in place.
`--host-check` covers serial evidence parsing only. In the guest, require
`whoami`, `pwd` and successful command completion for both users on each
disk-only boot. Use the same **relative** `session.txt` name but different
bytes. Verify the account records, UID/GID on the home, `Pictures` and
marker, and exact file bytes on stopped-disk copies. A cold boot here
means a second VM start, not a tested guest shutdown.

### Graphical account switching

**14.3B2.** The [desktop fixture](../tools/test-desktop-accounts.py) uses
the same disposable setup, then signs in `river → reed → river` in **one**
disk-only UEFI boot. Each visit requires a fresh listener, first composite,
shell panel and dock. In Terminal record `$USER`, `$HOME`, `whoami` and
`pwd`. In Editor paste before copying, then copy and paste a known string.
Verify the exact saved bytes and owners offline. In Settings change the
wallpaper and appearance, sample Settings, both panels and the backdrop,
then verify the first user's choices on return. As `reed`, also reopen Disk
Utility through the approved administrative path, close without performing
a disk operation and lock/unlock the same account.

**14.2J defect.** After the first sign-out Lumen printed
`bind(/run/lumen.sock) failed: errno=13` for `reed`, then `[LUMEN] ready`
without either panel. Aegis `kernel/net/unix_socket.c:name_register`
remembers the UID that bound a local name. Unlinking a file is not a
solution: the names are not filesystem entries.

**Handoff.** Move `IPC_BIND` from Lumen to Bastion. Bastion binds the
name before changing UID and passes a **new**, not-yet-listening socket to
Lumen with the two lock pipes. Lumen listens in the signed-in account and
requires success before reporting ready. No accept queue carries over.
No shared listener, unprivileged binder or kernel change is needed.
Loss of the manager's pipe outside lock also ends a responsive compositor.
The client socket name and Glyph wire protocol remain unchanged.

`SO_PEERCRED` checks the connecting UID before hello. Cross-UID exceptions
require UID 0, an exact executable and parent observed via procfs: the
two Vigil panels under PID 1 or Disk Utility under the current compositor.
This is not a durable instance binding. In particular, adoption can also
produce parent 1, and UID equality does not separate two sessions of one
account. The matched Wave 3 compositor additionally checks its outstanding
launch before accepting the cross-UID Disk Utility reconnect.

**Wave 3 · 14.3A6/D5.** On the existing private pipes, `R` means first
presentation, `L` requests lock, `U` acknowledges a verified unlock and
`S` reports reviewed sign-out after draining direct children. Bastion
requires both `R` and `S` and a successful terminal wait. Even a status-0
startup stub is a failure, not a login loop. The initial ready timeout is
300 seconds to accommodate encrypted emulation. No timeout applies while
waiting for the user. On protocol failure close the manager pipes and bound
the final wait; don't assume a blocked compositor was stopped. Never
mix the old lock-only pair and this pair.

```sh
d=build/v2/wave3/candidate
(cd "$d" && shasum -a 256 -c SHA256SUMS)
gmake session-test LIFECYCLE_SERVER="$d/server.iso" LIFECYCLE_DESKTOP="$d/desktop.iso" \
  OVMF_ARGS="--code $CODE --vars $VARS"
```

`session-test` runs both console logout variants, the two-boot server
fixture, live turnover/restart, installed account switching and a separate
cold draft installation. It never rebuilds the inputs. Use GNU make
(`make` on Linux) with the matching development pair. For Wave 2 run the
individual account fixtures **without** `--jobs` and omit draft recovery.

### Installed jobs and identity

**14.3B3/B8.** Both account fixtures accept `--jobs`. Per surface and
account use fresh relative filenames. Check UID/GID and bytes offline:
`whoami | cat`, `pwd`, a redirected literal heredoc piped through `cat`,
a background completion marker and status 130 after interrupting a pipeline
and then a second foreground command. The interactive lexer previously
treated the body and delimiter as new commands. It now waits for the same
delimiters used in script mode, without parsing body text as shell syntax.

For both accounts compare `$$` with the running getty PID from `vigictl`
and a different PID from a fresh `stsh -c`. The console login shell reports
baseline plus `CAP_DELEGATE`, `CAP_QUERY` and `PROC_READ`. Both PTY shells
and the independent interpreter report baseline only. The check compares
the shell's own `caps` output, **not** all kernel slots or a direct reading
of private authentication flags. Keep the [mocked migration checks](../user/tests/auth-migration/run.py)
separate. A successful identity switch is not administrative authorization.

## Process ownership

**14.3A3.** Source map for the separate Aegis checkout, not a proposed kernel
change. A child belongs to its parent **thread group** for waiting. A POSIX
process group, terminal foreground group and graphical login are different
sets of processes.

| Operation | Source rule | Consequence |
| --- | --- | --- |
| `sys_fork` in `kernel/syscall/sys_process.c` | New PID/TGID; parent ID is the caller's TGID. Inherit PGID and SID. | A later job-control operation can change PGID. |
| `sys_spawn` in `kernel/syscall/sys_exec.c` | New PID/TGID; same parent rule. New PGID and SID equal the child's PID. | An app can be a direct child of Lumen but not in Lumen's POSIX session. |
| `sys_execve` | Replaces the current image. | A login shell reached via exec does not introduce a new parent. |
| `sys_waitpid` | Matches process leaders whose parent ID is the caller's TGID, with an optional PID/group selection. | Threads share child ownership. An arbitrary ancestor cannot reap a grandchild. |
| `reparent_children_locked` in `kernel/sched/sched.c` | Only the final live member's exit transfers remaining children to PID 1. Already-dead adoptees trigger notification. | Adoption does not terminate a living child or prove that its status was collected. |
| Terminal session leader exits | The normal exit path can send HUP/CONT to the controlling terminal's foreground group. | That is not a general logout operation for every background job or application. |

In [`stsh`](../user/bin/stsh/exec.c), interactive pipeline stages share a
job group. The shell transfers the foreground terminal to the job and
regains it after a wait; background execution returns without that wait.
Ignoring `SIGCHLD` does not replace explicit waits on this kernel.

**Next observation:** record PID, parent ID, PGID, state and actual reaper
for an interactive child, a background job and a grandchild when its
parent exits first; compare leader-thread exit with last-thread exit.
`kernel/fs/procfs.c:gen_stat` currently pads the SID field with zero.
Mark SID unobserved unless a reliable source exists; do not interpret the
placeholder as a real session ID.

## Survivor policy

**14.3A4 · Approved for A5, not blanket permission to signal processes.**
Lock pauses display access, not the work. Cancelling sign-out or
unsaved review leaves the entire session alive. On confirmed logout, or
loss of the compositor, stop work owned by that login. Reject the alternative
of preserving arbitrary detached processes: detachment is not registration
with a durable job owner. Never sweep by UID, title, SID or PGID.

| Class | Stop request on logout or compositor loss | Owner and final wait |
| --- | --- | --- |
| Direct apps and Files-launched children | Ask participating clients to quit after review. If the display is lost, its disappearance is not proof of exit. | Lumen for direct apps, Files for its own launches; the actual parent waits. |
| Terminal and Quick Terminal | Close the session's PTYs and ask their shells to finish foreground **and** background jobs. Do not infer termination from a closed master. | Terminal or Lumen waits for its shell; the shell waits for its jobs. |
| Detached helpers, including transfers | Cancel through their originating session owner. No implicit exception for a double fork. | Spawner waits. Only an explicit, separately approved persistent service could take ownership. |
| Reconnecting shell panel and dock | Keep the services. Clear session state and require new snapshots before showing the next account. | Vigil stops/restarts and reaps the services, not Lumen. |
| Bastion and Lumen | End the display pair. A fresh greeter is not evidence that other work stopped. | Bastion waits for Lumen; Vigil waits for Bastion. PID 1 is the final reaper for orphans, not proof they exited. |
| Boot services and unrelated sessions | Keep running. A desktop sign-out is not machine shutdown or a remote logout. | Their own supervisors retain responsibility. |

Deadline: **five seconds total**, shared across the session, not
per child. Start after confirmation and dirty-work resolution, or at
detected display loss. Never time out a person's save decision. Then only
an authorized owner with a verified live instance may escalate; require a
terminal wait or report unresolved ownership. If a parent dies first, PID 1
can reap an adopted child but cannot reconstruct its originating session
from parentage alone. Do not claim isolation on an incomplete teardown.

### Direct waits and the remaining survivor

**Wave 3 control only.** The compositor stops dispatch, asks clean clients
to close on confirmed sign-out, closes client sockets and the Quick
Terminal master, and drains its **existing** waiter for at most five
seconds total. A responsive compositor also drains on manager loss.
EOF isn't proof of exit. Terminal waits up to 500 ms for its own shell;
Files collects its own children even without focus. Panels are disconnected,
not asked to exit. `direct children drained` means `ECHILD`, not that
every descendant stopped. A hard compositor loss can skip all of this.

The matched Glyph PTY launcher passes `--pty-session` to interactive
stsh. An ordinary exit returns 0 to the emulator, even for `exit 124`.
An incomplete child drain reports 124. This private convention doesn't
change `$?` while running, scripts or console login status. Terminal
forwards an unresolved shell wait to its parent. Lumen withholds `S` on
an unresolved direct Terminal or Quick Terminal wait. It cannot infer a
lost association after Files exits, or identify all detached jobs. Vigil
can restart the greeter after a failure. This **does not** guarantee
isolation or undo effects of a surviving process.

```sh
d=build/v2/wave3/candidate
python3 -B tools/test-session-lifetime.py "$d/desktop.iso"
# Negative reproducer, not part of the passing qualification target:
python3 -B tools/test-session-lifetime.py "$d/desktop.iso" --wave3-survivor
```

The first check closes a Files-launched Terminal before Files, then
closes Files before Editor. Editor must still save. Leave two direct
apps and a Quick Terminal open when confirming logout. Require exactly
the expected accepted launches, first frames and waits. The negative
case schedules a delayed marker in a disposable live home and checks
for an unresolved handoff and completion after re-entry. Never count
reproduction of this gap as passing the survivor policy.

The Aegis signal check is `CAP_KIND_PROC_READ` with `CAP_RIGHTS_WRITE`,
not a separate `PROC_WRITE` token. Lumen already has this broad grant;
it does **not** identify safe targets. Do not add grants or assume a
recycled PID is safe. The PTY shell doesn't have this grant.

### Kernel login scopes

**14.3A5 · Approved implementation, local development only.** Aegis
`kernel/include/login_scope.h` defines private syscall 523. [Vigil](../user/bin/vigil/main.c)
uses its scoped fork **only** for `console` and `greeter` launches. The
child is already a member when it first runs. A generation is never a
PID, credential or extra capability. Fork, thread clone, vfork and spawn
inherit membership. Exec, changing identity or POSIX session, double fork
and adoption do not release it. This covers Bastion, Lumen, their clients
and PTYs, not separately supervised panels, network daemons or another
login. The boot sound is a Bastion descendant, not a durable service.

Only unscoped PID 1 with process-management write authority can create
or cancel a generation. An ordinary caller can only query whether **it**
is scoped. Aegis refuses new work in a closing generation and tags a
concurrently publishing child with the same stop. Termination runs through
ordinary signal delivery, not forced removal of a task or its stack.
The count includes threads and zombies; it is not a count of `waitpid`
results. PID 1 reaps orphans using its existing nonblocking wait loop.

In the [PID-boundary build](v2-passes.md#143-power-and-resources), the
low word, like the generation, is positive and at most `INT32_MAX`.
Creation across all routes consumes boot-unique IDs. Failed creation can
leave gaps. Permanent exhaustion returns `ENOSPC`, including for a scoped
fork, without publishing a new task. Reaping doesn't reset either counter.

Lumen closes the old listener **before** disconnecting the panels.
Otherwise an immediate reconnect could queue on a compositor no longer
accepting hellos and fail at exit. The listener is no longer needed to
hold off the next greeter during direct waits: Vigil retains the scope
until the final reap. No `IPC_BIND` grant was added or transferred.

| Event | Required response |
| --- | --- |
| Lock, failed unlock, cancellation, unsaved review | Keep the login. No deadline runs while the user decides. |
| Confirmed logout after review | Lumen sends `D` to start teardown. Its existing direct waiter gets two seconds. `S` and exit 0 report resolved direct waits. Exit 124 after `D` without `S` means a reviewed handoff, **not** a clean direct wait. |
| Startup, invalid protocol or compositor loss | Bastion treats an early zero exit, a signal or an unreviewed 124 as failure. From `D`, its 2.5-second budget includes Lumen's wait; closing the pipes does not reset it. No unlock after pipe loss. |
| Root exit or service stop/restart | Vigil retains the generation. On manager loss allow an initial 250 ms for EOF. Request `TERM`, escalate to `KILL` at one second, report failure at two seconds. These limits fit inside the shared five-second budget; they do not promise real-time scheduling. |
| Remaining tasks, timeout or syscall error | No replacement, even on manual restart. `Stopping` becomes `Failed` on error or timeout. Retry cleanup without blocking other services. Never count a late recovery as successful turnover. |
| Root reaped **and** zero members | Emit `scope drained`, then classify the saved wait result. Both verified logout paths reset the retry budget; crashes still consume it. Restart with a new generation; never repeat boot autologin. |

The five-column service snapshot is unchanged. A closed PTY, `S`, an
unresolved-job diagnostic, `session ended` or a new greeter alone is not
final-wait evidence. A matching kernel is mandatory: `ENOSYS` is a failed
launch, not a request to use ordinary fork. Roll back the **whole** pair.
This is not a promise about machine shutdown, remote-login ownership,
effects already committed, unattended saving or general account isolation.

```sh
d=build/v2/lifetimes/handoff
(cd "$d" && shasum -a 256 -c SHA256SUMS)
gmake login-scope-test LIFECYCLE_SERVER="$d/server.iso" LIFECYCLE_DESKTOP="$d/desktop.iso" \
  OVMF_ARGS="--code $CODE --vars $VARS"
```

The [diskless tests](../tools/test-session-lifetime.py) require a job's
start marker, no late write after re-entry and the same DHCP/SSH or
panel service rows. The desktop checks exercise a Quick Terminal background
job (`--unfinished`) and a standalone Terminal foreground job (`--foreground`).
Both cancel sign-out and lock/resume before confirming.
The [installed check](../tools/test-desktop-accounts.py)
uses `--jobs --scopes`: leave a delayed job on both account switches,
check the handoff order, then verify each start marker's bytes and owner
and the absence of its late file on the stopped disk.

For `--display-loss` use **only a disposable copy** of the desktop root.
Link [session-loss-probe.c](../tools/session-loss-probe.c) into that copy's
Lumen with `-Wl,--wrap=write`. The probe calls `_exit(97)` after the lock
request, bypassing normal teardown. Require a failed session, scope drain,
one service error, a fresh manual login and no delayed write. Never package
this binary as a candidate.

For `--detached`, start from another copy. Build Vigil with
`-DVIGIL_TRACE_UNMANAGED_WAITS` and install the unprivileged
[detachment fixture](../tools/session-detach-probe.c) as
`/apps/scopeprobe/scopeprobe` with `name=Scopeprobe` and `exec=scopeprobe`
in `app.ini` (separate lines). No extra capability policy is needed.
Its launcher double-forks through `setsid`; the grandchild re-execs,
checks membership after adoption and retains only the inherited diagnostic
output. Lumen and Bastion must complete their ordinary waits. The same
helper must then acknowledge `TERM`, die by `KILL` and have exactly one
PID 1 wait before the drain and next greeter. A successful **direct**
wait isn't sufficient, even when no shell reports a problem.

For `--no-abi`, pair new Vigil with the old Wave 3 kernel **only in a
disposable server image**. This deliberately prevents login. The fixture
requires six `ENOSYS` failures, no shell, no prompt and no seventh launch
in the next eleven seconds. Never use an installed system for this check.

## Desktop failure recovery

**14.3D4.** Use an unsigned, live-autologin x86-64 development ISO with
the matched Aegis, Vigil, Bastion, Lumen, clients and fixed dock. Provide
the three local component source directories with their matching `toolkit/`
trees. Use the original x86 musl compiler, static compiler and strip tool.
Have the normal x86 Limine files, `build/limine`, `xorriso`, mtools,
e2fsprogs, `sha256sum`, Python 3.11+ and QEMU available. Run guests serially.

```sh
d=build/v2/recovery
(cd "$d/fixed" && shasum -a 256 -c SHA256SUMS)
gmake session-probe-media LIFECYCLE_DESKTOP="$d/fixed/desktop.iso" \
  LUMEN_SRC="$d/probe/src" SHELL_SRC="$d/shell" DOCK_SRC="$d/dock" \
  MUSL_CC="$PWD/build/installer-dev/cc" STATIC_CC="$PWD/build/installer-dev/static" \
  STRIP=x86_64-elf-strip
(cd build/session-probes && shasum -a 256 -c SHA256SUMS)
gmake desktop-recovery-test LIFECYCLE_DESKTOP="$d/fixed/desktop.iso" \
  SESSION_CAPTURES="--captures $d/checks/matrix"
```

These are the local paths for this pass; point the variables at your
matching inputs elsewhere. [The builder](../tools/build-session-probes.py)
extracts the boot modules, checks the factory descriptor and update ELF,
and requires byte-identical stripped normal builds before injecting faults.
It invalidates the previous manifest before rebuilding. Use a separate
build tree to keep earlier controls. The recovery target compares the
original ISO with the staged input copy and checks the manifest before
booting any guest. The newer builder adds `power.iso` and `actions.iso`
to the original four files. Each new test requires its own manifest entry;
do not rebuild in the directory containing an earlier control.
It does not fetch, re-pin, grant capabilities or write to the source ISO.
Only `desktop.iso` in `build/session-probes/` is the original input copy.
The named probes are **diskless test media only**: raw ESP in
place of the installer template, `proc_trace`, and intentionally substituted
binaries rather than publishable packages. Do not install the probes.

| Input | Fault and required evidence |
| --- | --- |
| `lumen.iso` | [One boot](../tools/test-desktop-recovery.py), three abrupt `_exit(97)` paths. First after listen but before the manager's `R`, then during keyboard dispatch with Calculator and a Quick Terminal job, finally after Bastion draws lock. One failure and one final drain each, a manual greeter within 15 host seconds of the boot autologin notice or triggering key, and no repeated autologin or stale unlock. |
| `lumen-shell.iso`, `citadel-dock.iso` | [One real panel](../tools/session-panel-probe.c) exits on its first connection attempt. Require an automatic replacement under PID 1, the other panel unchanged, the failed service in the desktop history, fresh actions and a clean sign-out. |
| `power.iso` | [One test-only wrapper](../tools/session-power-probe.c) refuses the first confirmed shutdown signal. The desktop must remain usable for dismissal and an explicit second confirmation. Require exactly one PID 1 transition and one guest S5. |
| `actions.iso` | [Window and launch actions](v2-app-lifecycle.md#close-quit-and-unanswered-requests) with two same-title windows per test client. Normal Lumen and Vigil, no force-test backdoor. |
| Normal desktop | [Independent service control](../tools/test-panel-recovery.py) with `vigictl`: restart each panel in use; stop each while locked and start it after unlock. Check the old PID against TERM, compare service rows, keep the original Files, launch Calculator via the dock, return to Files and create a folder through its menu. Verify logout, manual re-entry, fresh actions and another complete logout. |

The [loss wrapper](../tools/session-loss-probe.c) is linked only into
the probe. It bypasses normal compositor shutdown, not the scheduler or
the manager. Startup sound helpers exit with Bastion's executable name:
use the actual supervised PID. During active and locked loss, match
the application, PTY, job and sleeper to their creators. Check real
adopted waits for the direct children, cancellation and exit of the job
tree before zero, and no late file after the original deadlines. A
non-init parent can still wait for its own child. On the fourth login,
require functioning input, fresh presentation, direct waits and a clean
sign-out. Panel disconnects aren't process exits. A half-finished hello
can return `EIO`; the fixed dock retries once on a new socket and resumes
waiting on refusal. It still fails on an incompatible protocol.

## Machine power transitions

**14.3F1–F5.** [Reboot](../user/bin/reboot/main.c) now execs
[shutdown](../user/bin/shutdown/main.c) with `--reboot` rather than
resetting under its own capability. The helper signals Vigil (`SIGINT`
for restart, `SIGTERM` for power off). The first request wins. Returning
from the helper means the request was sent, not that the machine stopped.
The command line is a direct request, not desktop document review.

The shell and [Settings](lumen-settings-pass143.patch) send
`request-restart` and `request-shutdown` to Lumen. Legacy `reboot` and
`poweroff` names also require local confirmation. Lumen owns **one**
prompt, defaults to Cancel, asks an unsaved client to review instead
of powering off and checks again at dispatch. Setup blocks dispatch.
A failed signal opens Error Viewer; dismiss it and request again.
There is no raw reboot fallback. Once the signal succeeds, PID 1, not
the disappearing desktop, owns the result.

[Vigil](../user/bin/vigil/main.c) disables respawns, marks requested
stops, sends TERM to supervised roots and repeatedly runs its ordinary
wait and scope-drain logic. It bounds wait batches to avoid starving
the clock. Unresponsive roots get KILL after one second; each login
retains its own escalation clock. The shared **five-second** shutdown
deadline is not multiplied by the number of services. Success requires
no pending root, every retained generation drained and `ECHILD`.
An unresolved terminal job at compositor exit is a handoff, not a pass.
No scanning by UID, arbitrary PID sweeps or new grants.

After the drain, require a successful Aegis sync before the final power
call. `end=prepared` means only that the userspace drain and sync succeeded.
The kernel completes its own barrier; a return is failure. On sync failure
or returned power call, append `end=failed` and retry once from sync.
A failed drain or exhausted retry leaves PID 1 stopped with services down;
the serial diagnostic is not a recovery UI. A log alone cannot prove
completion or distinguish every possible power cut.

```sh
d=build/v2/power
gmake power-test LIFECYCLE_SERVER="$d/pid/server.iso" \
  LIFECYCLE_DESKTOP="$d/pid/desktop.iso" OVMF_ARGS="--code $CODE --vars $VARS" \
  POWER_CAPTURES="$d/checks/repeat-power"
gmake power-retry-test LIFECYCLE_DESKTOP="$d/pid/desktop.iso" \
  SESSION_PROBES="$d/probe-lab/build/session-probes" POWER_CAPTURES="$d/checks/repeat-retry"
```

The [driver](../tools/test-power.py) uses fresh throwaway UEFI disks.
Only this mode adds QMP and `-no-shutdown`. Fence stale events before
sending input, require guest RESET, new installed mount, Vigil entry and
manual sign-in, then guest SHUTDOWN and stopped status. Reject host
quit, EOF, timeout or wrong cause. Check both boot IDs, the saved bytes
and the filesystem offline. Start a new VM on a copy for a second
manual sign-in after S5. Ordinary harness cleanup remains host teardown.

## Alternating session endurance

**14.3G1.** Run the [installed driver](../tools/test-session-endurance.py)
against ordinary development media, **not** a crash probe:

```sh
d=build/v2/recovery
gmake session-endurance-test LIFECYCLE_DESKTOP="$d/fixed/desktop.iso" \
  SESSION_COUNT=3 OVMF_ARGS="--code $CODE --vars $VARS" \
  SESSION_CAPTURES="--captures $d/checks/endurance"
```

Use the same disposable UEFI prerequisites as the account fixture above.
Three is the default and minimum (`river → reed → river`); each additional
visit switches identity. Each visit must return to a fresh greeter, including
the last. Before opening a PTY, compare Monitor's task count to the running
services plus init, Lumen and Monitor. Check for one Bastion, no `stsh`
and no zombie. Compare desktop/greeter pixels outside clock regions and
require new Editor and Terminal images. Save a visit-specific document
and leave an armed background job in Terminal at confirmation.

An independent checker correlates launch attempts, first frames, direct
waits, shell PID, exact job/sleeper cancellations and increasing generations.
Accept either cancellation before a clean direct wait or a reviewed
handoff followed by scope cancellation. Verify service rows, file bytes
and UID/GID on the stopped disk after `e2fsck -fn`. A missing start, late file or
reused result fails even if a new greeter appeared. `--host-check` on
each driver uses synthetic evidence only. Task counts at these matched
points do **not** measure descriptor or memory growth (G2), prove general
isolation or qualify the [G3 targets](v2-roadmap.md#session-endurance-targets).

### Resource measurement contract

**14.7C1 / 14.3G2, before sampling.** Use one private installed copy,
the same 1536 MiB guest and workload as G1. Never install a diagnostic
kernel or add a process-control grant. Compare idle manual greeters after
logout and idle desktops after both panels reconnect but **before** launching
Monitor. Discard visits 1 and 2 (one per user, including account creation)
for trend comparisons only. Require at least six visits and complete samples
even during warm-up. Compare desktops per user and greeters to greeters.

- Expect exactly init, Bastion, Chronos, DHCP, sshd, shell panel and dock;
  only a desktop adds Lumen. Reject threads, zombies, stopped tasks, missing
  or extra members and changes to persistent PIDs. Count open slots per
  process via `/proc/PID/fd`, excluding the sampler's own directory handle.
  Allow **no** descriptor drift after warm-up.
- Record `VmSize` (mapped KiB, including aliases) per process and system
  `MemFree` (free 4 KiB pages expressed in KiB). RSS is **unknown**.
  Against the first comparable post-warm-up sample flag growth above
  **128 KiB per process** or a free-memory drop over **2048 KiB**.
  Flag a strictly increasing three-sample run totaling more than 64 KiB
  even inside those budgets. These are investigation triggers, not proof
  of a leak or permission to discard a bad sample.
- Calibrate on a 4 MiB private mapping before and after first touch and
  two shared views of one 4 MiB object. Check alias visibility, unmap both
  views, close the descriptor, and measure residuals. Allow 512 KiB of
  global memory noise during calibration. Report scan duration separately;
  sampling is not atomic and no per-task resident inference is valid.

```sh
d=build/v2/power
gmake session-metrics-test LIFECYCLE_DESKTOP="$d/pid/desktop.iso" \
  STATIC_CC="$PWD/build/installer-dev/static" STRIP=x86_64-elf-strip \
  OVMF_ARGS="--code $CODE --vars $VARS" SESSION_COUNT=6 \
  SESSION_CAPTURES="--captures $d/checks/repeat-metrics"
```

[The driver](../tools/session_metrics.py) rebuilds the normal init and
requires a byte match before replacing it **only on the disposable disk**.
The [sampler](../tools/session-metrics-probe.c) wraps idle sleeps; there
is no extra service. Use the compiler and strip tool that produced the
development image. This is independent of the diskless soak below.

If QEMU runs on a different machine, prepare both Vigil variants on the
build host with the same `STATIC_CC` and `STRIP` as above:

```sh
export STATIC_CC="$PWD/build/installer-dev/static" STRIP=x86_64-elf-strip
mkdir "$OUT/probes"
PYTHONPATH=tools python3 -B -c \
  'from pathlib import Path; import session_metrics, sys; session_metrics.build(Path(sys.argv[1]))' \
  "$OUT/probes"
(cd "$OUT/probes" && shasum -a 256 normal measured > SHA256SUMS)
```

Transfer the pair with the test media, verify the checksums on the runner,
then add `--metrics-probes DIR` to the `--metrics` guest command. The driver
still compares `normal` to the stopped installation byte for byte and
checks `measured` after writing it. Never put either fixture in release media.

### Graphical soak control

`gmake soak-test SOAK_SECONDS=600` builds dedicated media and passes the
same duration to guest and checker. Use a fresh build/output directory.
For existing test media run `python3 -B tools/test-soak.py ISO NEW_DIR
--seconds 600`. The default is 600; supported controls are 120–86400 in
steps of ten seconds. The test-only boot entry supplies `soak_seconds`;
the worker retains its 600-second default for older control images.
The checker rejects mismatched or repeated banners, missed heartbeats,
stalled roles, missing app frames or reaps and a stalled top-bar clock.
The [supervisor](../user/bin/stresstest/main.c) writes each heartbeat
and its newline together in one aligned console write. A short write
fails the run. A second diagnostic joined to a heartbeat is still a
malformed report, even if all five counters are present.
Neither the [short control](v2-passes.md#143-power-and-resources) nor
synthetic hour-long input qualifies the full G3 targets.

### Scaling the guest checks

Use a fresh capture directory per run. Run the short control first and
stop on a failure. Do not add the pilot count to the longer run. These
commands refer to the [local continuation inputs](v2-passes.md#143-app-actions-and-publication).
Use GNU Make, the same SDK and compilers as the development desktop,
QEMU and OVMF. `CODE` and `VARS` name the read-only firmware source files;
`OUT` is a new path. No existing installation is a test target. The
hour image is built from the same root, kernel, firmware and ESP bytes
as the 600-second control, with only the requested duration changed in
the boot configuration.

```sh
set -eu
d=build/v2/continuation
p=build/v2/power
b=$d/lab/build/session-probes
iso=$d/pilot/desktop.iso
export STATIC_CC="$PWD/build/installer-dev/static" MUSL_CC="$PWD/build/installer-dev/cc"
export STRIP=x86_64-elf-strip
for test in app-actions-test app-capacity-test; do
  gmake "$test" LIFECYCLE_DESKTOP="$iso" SESSION_PROBES="$b" \
    SESSION_CAPTURES="--captures $OUT/$test" || exit 1
done
gmake draft-publication-test LIFECYCLE_DESKTOP="$iso" \
  DRAFT_APPS="$p/reviewed/apps" DRAFT_SDK="$d/work/lumen/toolkit" \
  OVMF_ARGS="--code $CODE --vars $VARS" SESSION_CAPTURES="--captures $OUT/publication"
(cd "$d/aligned" && shasum -a 256 -c SHA256SUMS)
python3 -B tools/test-soak.py "$d/aligned/120/soak.iso" "$OUT/pilot" --seconds 120
python3 -B tools/test-soak.py "$d/aligned/600/soak.iso" "$OUT/control" --seconds 600
python3 -B tools/test-soak.py "$d/aligned/3600/soak.iso" "$OUT/hour" --seconds 3600 --min-cycles 1000
python3 -B tools/test-session-endurance.py "$iso" --metrics --lock-each --compact \
  --sessions 100 --code "$CODE" --vars "$VARS" --captures "$OUT/visits"
python3 -B tools/test-panel-recovery.py "$iso" --pairs 25 --captures "$OUT/panels"
python3 -B tools/test-power.py "$iso" --desktop --restarts 20 \
  --code "$CODE" --vars "$VARS" --captures "$OUT/resets"
```

- `--lock-each` locks on the saved visit-specific Editor window, requires
  a stable, distinct lock image per account and the same workspace pixels after unlock,
  then continues into the PTY job test. Require both lock messages before
  either unlock message, and all four before Editor exits. Within each
  pair either process can log first: Lumen logs after writing `L` and
  Bastion logs after writing `U`. Each record must appear exactly once.
  `--compact` keeps the per-visit
  frame hashes in `frames.log` and first/last pixels instead of hundreds
  of full PPM files. It doesn't skip screen comparisons. Pilot with six
  sessions. One hundred visits means 99 identity changes.
- `--pairs` defaults to two. Only the second pair uses locked loss;
  each additional pair adds one independent shell and one dock restart
  with a new path and service snapshot. Twenty-five pairs means fifty
  replacements in the **first** login, not fifty complete test boots.
- `--restarts` defaults to one. Use two before twenty. Each reset requires
  new sign-in, new armed-job marker, ordered waits, sync and QMP evidence.
  Only the first desktop visit creates the two documents. Later visits
  check the Editor bytes instead. Finish with S5, check the stopped disk
  and entire ESP, then boot a copy. Persistent logs cover the last two
  boots only; the continuous serial and QMP records cover all resets.

## Launch routes

**14.3C1 · Wave 2 source inventory, not a runtime reap audit.** These are
development sources, including the complete
[staged application series](../tools/stage-v2-apps.py). Lumen's
`src/lumen_server.c:lumen_server_hangup` removes proxy windows and shared
buffers on disconnect; this is not a process exit or a wait result.
Glyph 2.0 `lumen_window_info_t` carries a window ID, focus/minimized flags
and title, not a stable process or application instance.

| Request | Process parent and window | Exit observer |
| --- | --- | --- |
| Boot → Bastion → Lumen | Vigil supervises Bastion. Bastion forks/execs Lumen; the shell panel and dock are separate services that reconnect. | Bastion waits for Lumen. Vigil reaps its services. Bastion's double-forked startup sound is a separate helper, not a desktop application. |
| Dock, shell menu, Run, Applications or hotkey → app | A request via `lumen_invoke` or a hotkey reaches `lumen/src/main.c:comp_invoke`. Lumen spawns a bundle executable, or `/bin/applications` for the launcher. The child connects and creates its own windows. | Lumen drains `waitpid(-1, …, WNOHANG)` for its direct children. Only Setup gets special exit-status handling. An invoke or spawn log does not prove first paint. |
| Files → Open, Open With or Open in Terminal | `lumen-filemanager/src/main.c:launch` uses `SYS_SPAWN` directly with a document or directory argument. The child still connects to Lumen. Disk Utility instead goes through `lumen_invoke`. | **Files** drains its direct children without interpreting status. If Files exits first, apply the adoption rule above. |
| Standalone Terminal → shell | Terminal is a client of Lumen, launched by Lumen or Files. Glyph `glyph_pty_open_and_spawn` starts `stsh` in a new session. | Terminal observes PTY closure and requests hangup on close. Its exit log is not proof that the shell and all its jobs have been waited for. |
| Quick Terminal → shell | The dropdown lives inside Lumen (`src/terminal.c`). Glyph spawns the PTY shell as Lumen's direct child. | Lumen can reap that shell. Shell commands belong to `stsh`, not directly to Lumen. |
| Built-ins and helpers | Overview, Welcome, About and power requests do not launch ordinary bundle clients. Feeds separately forks/execs a background transfer helper (`feeds_net.c`). | No separate app exit for a built-in. Feeds polls its own helper; a helper failure is not a desktop app crash. |

The [document control](../tools/document_guest.py) showed both routes on
the same ISO: `[FILES] open=… editor_pid=14`, `[FILES] open=… terminal_pid=16`
and, after signing back in, `[LUMEN] window_opened=editor pid=31`. These
PIDs illustrate one run; do not hard-code them. The client connections,
file operations and exit markers do not report which process actually
collected each wait status.

See the [Wave 3 tracking implementation](v2-app-lifecycle.md) and
[client handoff](v2-session-clients.patch) for the changes to those launch
routes. **Two runtime scenarios for C3/C8:**

1. Launch Editor from Applications, observe a window and close it. Correlate
   the Lumen launch and wait once. Unknown bundle ID: no child or window.
2. Open the same file and a terminal from Files. Verify the path and working
   directory, then close child-first and parent-first on separate runs.
   A Lumen window must not be mistaken for a Lumen child. Record where
   status is lost rather than synthesizing an exit event from a title.

## Draft record proposal

**14.3E1 → E2.** Lumen's `lumen_review_changes` asks one participating
modified window to close instead of proceeding with sign-out or power.
That depends on a responsive client. [Editor](lumen-editor-pass07.patch)
checks original bytes before normal save; [Calendar](v2-catalog-clients.patch)
checks its whole notes file. Neither guard reconstructs a lost buffer.
Keep both. Never checkpoint to the original document.

| Glyph development SDK v1 record | Validation |
| --- | --- |
| `.lorica-drafts/` under the account database home, not `$HOME` | Owner-only directory and regular files (0700/0600). Check parents, reject links and compare open descriptors with named objects. No shared fallback. |
| Header: `LDRF`, version, header/total lengths, UID, client, document ID, window-instance ID, generation, path and payload lengths | Fixed-width fields with defined byte order. Use independent opaque IDs, including for untitled documents. Keep same-basename paths and concurrent windows distinct. Check all lengths before allocating. |
| Original: present/absent flag, bounded path, available file identity and digest of the bytes loaded | Distinguish absent from empty. A changed, missing or newly present target is a conflict. A recorded path is never authority to write. |
| Payload: exact Editor buffer, or Calendar date and pending note | Validate text and reject embedded NULs. Editor limit 512 KiB; Calendar ISO date plus at most 119 note bytes (`NOTE_SIZE` includes the terminator). An empty note may represent a pending deletion. |
| Integrity: checksum of header and payload, with checksum field cleared for calculation | Reject bad checksums, unknown schemas, overflow, inconsistent lengths and trailing bytes. Integrity checks detect damage; they do not authenticate content. |

**14.3E2 implementation:** Glyph 2.0.0 `lib/glyph/draft.h` and `draft.c`.
`glyph_draft_begin` generates two opaque 64-bit IDs with `getentropy`.
The 98-byte little-endian header and exact path/text bytes use FNV-1a
for damage detection. `glyph_draft_write` alternates between two slots:
failed ext2 replacement must not target the last valid generation.
`glyph_draft_visit` reports independent valid drafts even if another ID
fails. `glyph_draft_read` returns owned text. `glyph_draft_discard` checks
generation and removes the fallback first. Serialize mutations per ID;
this is not a multi-writer transaction. Directory read failures on Aegis
can look like EOF. A scan is not proof of completeness. No automatic
eviction or power-loss guarantee.

### Explicit client checkpoints

**Wave 3 · E3/E4.** In [Editor and Calendar](v2-session-clients.patch)
choose **Keep Draft** (Ctrl+D) to checkpoint the unsaved work, or **Keep
and Close** (Ctrl+K) to close after a successful checkpoint. Saving or
explicitly discarding removes the reviewed generation and fallback.
An unsuccessful save leaves recovery available.
Recovery is per account. **Later** is the default and reoffers next launch.
**Restore** opens unsaved content. **Discard** removes only that record.
Concurrent cooperating windows skip an exclusive, empty claim in volatile
`/tmp`. Killing the owner can leave it claimed until reboot.

An Editor launched by Files filters by exact path. Launching Editor without
a path also offers unnamed work. Restore always requires Save As, never
opens the stored path for writing. Calendar restores to the recorded date;
changes to its notes file require an extra replacement review, and even
confirmation cannot bypass the ordinary whole-file check. A successful
replacement keeps other dates. Neither client grants additional authority.

### Editor idle recovery

The [current desktop](v2-studio.md) also checkpoints each modified
Editor tab three seconds after its last edit. This includes unnamed and
background tabs. A checkpoint leaves the document unsaved and never
changes its original file. A failed checkpoint shows a warning. Retry
with Ctrl+D or continue editing to schedule another attempt. Undo back
to the saved bytes removes an automatic draft. If you explicitly kept
a draft, its latest checkpoint survives the undo. Calendar continues to
use explicit checkpoints.

The [live test](../tools/test-project-resume.py) with `--checkpoint`
keeps a short draft, adds more text and waits for the idle checkpoint.
It then undoes the edits, closes and relaunches Editor, restores the
updated draft and compares the saved bytes with the full text.

**E5 · Installed workflow.** The [installed test](../tools/test-draft-recovery.py)
keeps two explicit Editor versions, waits for a third automatic version
and keeps one Calendar note. It leaves a Calendar suffix uncheckpointed,
edits the originals independently, syncs and ends QEMU with both clients
open. Use `--explicit-only` for older Editor builds without idle recovery.
After a cold boot it checks that the other user has no offer, then tests
Later, Restore, a failed Save As, conflict cancellation and review, discard
and clean reopen. It compares exact bytes on stopped disk copies. The test
stops after synchronization, outside a write, rename or directory sync.

**Publication boundaries.** The [second installed test](../tools/test-draft-publication.py)
starts with a private two-account installation. It requires byte-identical
normal builds of Editor and Calendar before linking the
[stop probes](../tools/draft-cut-probe.c). On each of two copies, stop both
clients at their second checkpoint: immediately before rename or after
Glyph's directory `fsync`. Check the offline filesystem, owner and slot
names. Replace only the two programs with their original bytes and cold
boot. The second user gets no offer. The owner saves the recovered Editor
document under another name and the recovered Calendar note on its date.
Compare exact bytes, the unchanged original and the full ESP. This tests
completed syscall boundaries, not a torn filesystem operation.

**Publication and failure cases for 14.3E2–E5:**

1. Stage the next generation privately beside the current one. Check every
   write, sync, close and publication step. A short write, `ENOSPC`, failed
   sync or failed rename must not clear dirty memory or destroy the previous
   valid draft. Ignore unfinished temporary files on restart.
2. Interrupt before publication: offer only the previous complete generation.
   Interrupt after publication: validate what survived. Glyph's ordinary
   `document.c:commit` syncs the temporary file before rename, not the parent
   directory. Verify actual filesystem durability on disposable installed
   media; do not promise unconditional power-loss protection.
3. Valid record: offer **Restore**, **Later** or explicit **Discard**. Restore
   to unsaved content. On conflict, preserve the current file and require
   an explicit save destination or reviewed replacement. Later reoffers;
   discard removes only that draft. Failed save keeps it. Verify source
   bytes after each choice, including changes to another Calendar date.
4. Editor reuses the same two slots for each draft. It warns on a failed
   checkpoint and keeps unsaved edits in memory. It has no quota controls
   or automatic eviction. Retention controls remain future work.
