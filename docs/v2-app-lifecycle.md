# 14.3 · Application identity and failure events

[Launch routes](v2-sessions.md#launch-routes) · [Service policy](v2-sessions.md#vigil-policy) ·
[Assignments](v2-work-plan.md#143c-application-lifetime)

**Wave 3 · 14.3C3/C8 and D2.** Glyph's development `launch.h` keeps
parent-local attempts, not a global registry. Lumen and [Files](v2-session-clients.patch)
each have a separate table. Lumen can attribute a direct child's first
frame without changing the client protocol. The panel and Monitor changes
below remain proposals; Files results are not imported into Lumen.

The [display handoff](v2-sessions.md#graphical-account-switching) checks
admission first. Association additionally requires a pending direct child,
the kernel's peer PID and matching executable and parent from procfs.
Store only the attempt on the connection. A terminal wait retires it; a
later frame can't resolve against a reused slot. The [local Aegis build](v2-passes.md#143-power-and-resources)
stops at the signed PID limit rather than wrapping. These snapshots don't
establish identity across boots, thread handoffs or unrelated process lifetimes.
They confer no authority. A failed association leaves a local peer window-only.

## Identity

| Key | Source and lifetime |
| --- | --- |
| Application ID | Exact bundle directory ID from Glyph `apps.c:glyph_apps_find`, not display name, package, executable or document. Lumen handles `applications` explicitly. Files knows the bundle for each fixed opener. Many launches can share an ID. |
| Launch instance | `(scope, producer, attempt)`. Scope is one Lumen lifetime for apps, one Vigil boot for services. Lumen, each Files instance and Vigil count their own accepted attempts **before** spawn, including failed starts. Two Files parents may both start at 1. |
| Child | Successful spawn adds a parent-local `PID → instance` entry. Capture the instance at the terminal wait, then retire the entry. Never resolve delayed results by PID. Reuse gets a new instance; in-place exec does not. |
| Connection | One accepted client lifetime, not an fd or array slot. Start **unassociated**, even on reconnect. At most one verified live launch per connection; zero or many connections per launch. |
| Window | Lumen `src/lumen_server.c:find_proxy` uses `(connection, window_id)`; IDs start at 1 per connection. `src/compositor.c:comp_add_window` assigns each window a desktop `gid` for activation. Built-ins can have a `gid` without a client or launch. |

Never recycle instance or window keys within their scope. Refuse allocation
on exhaustion rather than wrap or evict live entries. Lock keeps the scope;
sign-out or compositor loss ends it. Reconnecting panels discard old
selections and wait for a complete current snapshot.

`spawned=… pid=… attempt=…` replaces the misleading `window_opened`
line. `CREATE_WINDOW` allocates; first `DAMAGE` presents. Attribute
those milestones only to a verified launch. The dock lists presented,
chromed windows that are visible or minimized. Absence proves neither
exit nor a hang.

The [Afterglow](v2-afterglow.md) dock keeps ordering by `gid` across
focus changes and cancels pending clicks when a target is replaced.
`apply_window_list` still uses `glyph_window_icon_id` to match titles
to pins. A title change can move a window to a different slot. This is
presentation, not verified grouping. Activate or restore by `gid`; a stale
selection must not become a launch. Unassociated windows support window
actions, not app-wide Quit, Force Quit or crash attribution.

Destroy removes one window. `lumen_server_hangup` removes that connection's
proxies and mappings, **not** a child entry. Conversely, a terminal wait
retires all links to that instance even if socket cleanup comes later.
No link or diagnostic grants process-control authority.

## Close, Quit and unanswered requests

**14.3C5–C7, matched development builds.** `Alt+W` uses the focused
window's close callback. `Alt+Q` asks the **one direct launch** behind
the focused proxy to quit. Neither shortcut is an IPC verb. This does
not change `Ctrl+Alt+Q` (sign-out), add a client grant or change v2 wire
layouts. Rebuild Lumen with the matching Glyph `launch.h` and library.

| Observation | Action |
| --- | --- |
| No binding, built-in, panel, unpresented or elevated window, Setup or Disk Utility | No app-wide action. Files owns its own openers. |
| One or more `MODIFIED` windows on that launch | Restore and request review of **one**. Never time a person's decision or send another close behind the prompt. After resolving, request Quit again. |
| Clean verified launch | Send a normal close to each window. A partial/failed send cannot start a watch. Terminal and multiple connections are cooperative only. |
| Idle or minimized without a Quit request | No timer. Not painting is not evidence of a hang. |
| Fully delivered Quit, five monotonic seconds without observable activity on the single connection | Recheck the live launch and offer Force Quit with Cancel selected. This is **not** a general responsiveness detector: v2 has no ping. |
| Traffic, disconnect, reconnect, lock, focus change, Overview or terminal wait | Drop the watch and any pending confirmation. No automatic retry. |
| Explicit local Force Quit selection | Process replies and waits first. Match focused `gid`, original connection attempt, pending direct child, PID, executable, live leader, UID and parent again. Reject queued input/hangup, missing clock or evidence. |

Lumen's existing service grant permits signalling. Its sole waiter cannot
release the child PID between the final check and the single positive-PID
request. No group, descendants or other instance of that app are selected.
Only the matching signal **wait** records a forced exit; other failures
remain visible. In-place exec is not a new child. This is not a kernel
process handle, a way to stop arbitrary threads or a promise that ending
the leader stops all its work.

The diskless [driver](../tools/test-app-actions.py) uses an ordinary
[test client](../tools/session-action-probe.c), not a wrapper around the
compositor. It compares same-title windows and launches, checks a cancelled
two-edit review, rejects stale and recovered selections and exercises the
other launch after the real wait. `--capacity` separately fills six client
slots alongside the two panels, checks bounded refusal and reuse, then
exercises a window-only Files opener. Use only `actions.iso` from the
[matched probe builder](v2-sessions.md#desktop-failure-recovery).

## One producer per attempt

| Route | Authoritative outcome |
| --- | --- |
| Dock, shell, Run, Applications or hotkey → Lumen | `lumen_invoke` success means sent, not started. Unknown bundle: reject, no child or attributed crash. Lumen's existing `waitpid(-1, …, WNOHANG)` loop handles direct launches. Quick Terminal's shell is a separate wait, not an app. |
| Setup (`gui-installer`) | [Setup](../user/bin/gui-installer/main.c) closes its window and socket before login re-execs it in place. Reconnect needs a fresh binding, not another launch. Keep the singleton and sign-out guard until the matching wait. The status-1 hint is a presentation of that result, not proof of cause or a second event. |
| Files → Editor, Terminal or another opener | [Files](v2-session-clients.patch) spawns directly. It checks for pending waits at least every 250 ms while idle, not just on focus. [Disk Utility](v2-volume-clients.patch) goes through Lumen. If Files dies before waiting, [PID 1 adopts](v2-sessions.md#process-ownership) even an already-exited child. Drop the association: no attributed child event or service failure. Files' own exit is a separate Lumen wait. |
| Services | [Vigil](../user/bin/vigil/main.c) alone classifies service attempts, including panel restarts, under supervisor policy. Bastion waits for Lumen. Session turnover, panel reconnects, helpers and terminal jobs are not bundle crashes. |

For an **app**, report saved errno if spawn failed without a child.
Otherwise only the parent reports nonzero exit or signal at the terminal
wait, even before connect or paint. Exit 127 doesn't prove failed exec.
Exit 0 and an instance-matched expected stop are silent. A close request
alone doesn't excuse a subsequent failure. Pending/interrupted waits aren't
final; lost evidence means unknown. No second waiter or automatic relaunch.
The ledger refuses new work at 64 pending attempts or counter exhaustion.
Lumen's Error Viewer draws failures from the in-memory table separately
from the service text. Esc dismisses, Ctrl+L clears app history only.
Files has its own status message and local table. A failure during final
teardown need not open a window on a display that is going away.

## Failure record and history

The event ID **is the launch instance**. Consume a pending attempt once;
never deduplicate by subject, time, status or text. Clearing or eviction
must not rearm it. For services count the failure at Vigil's `service_error`,
not again on retry, exhaustion, status publication or log read.

- **Allowlist:** source (`app/Lumen`, `app/Files`, `service/Vigil`), scoped
  instance, resolved app or service ID (1–63 ASCII bytes, alphanumeric first,
  then alphanumeric, `.`, `_`, `-`), severity `error`, one of `start` (errno
  1–4095), `exit` (1–255), `signal` (1–127), and observation time in
  `CLOCK_MONOTONIC` milliseconds since boot or unknown. Use bounded counters
  (64 bits); no truncation or fabricated time. Do not compare across boots.
- **Copy** only class (`app` or `service`), validated ID, reason and number.
  Exclude free text, titles, paths, arguments, environment, user, clipboard,
  documents, credentials, raw logs and PID from the event itself. Reject
  invalid records. Debug lines such as Files' `open=…` are not inputs.
- **Apps:** keep the newest 32 complete failures in Lumen's private desktop
  memory. Viewers read that snapshot; no serial, system log or disk copy.
  Dismiss hides; Clear drops history, not pending launches or service data.
  Hide on lock; discard on scope end. Accept Files results only for verified
  outstanding attempts. Without a trusted handoff, keep them local to Files.
- **Services:** keep Vigil's existing bounds and ownership: first 128
  service errors per boot to logs, 64 KiB persistent log with previous-boot
  rotation. `/run/vigil-errors.log` can also contain kernel or previous-boot
  summaries. Lumen `src/error_viewer.c` polls by byte count into a 4 KiB
  text buffer. Neither offsets nor repeated lines identify events. Don't
  import this text as app failures or clear Vigil's history from a viewer.

`/run/vigil.status` changes with service state. In the [Monitor handoff](lumen-sysmon-pass085.patch),
`Failed`, `Exhausted` and `Retrying` are service issues; `Running` with a
last failure is a supervised PID and **history**, not a new error or proof
of health. Missing or torn data is unavailable. [Failed publication](../tools/vigil-diagnostics-test.c)
can leave a complete but stale snapshot. Treat it as last known only.
Legacy rows have no freshness proof; age alone doesn't establish staleness.

## Transition and checks

1. Start with parent-local tracking. The [v2 hello](../user/lib/glyph/lumen_proto.h)
   checks magic and exact version, not process identity. `WINDOW_LIST` is
   an array of `lumen_window_info_t` (gid, flags, title); both Glyph readers
   derive count from byte length. Don't extend it in place, reuse padding
   or encode IDs in titles. `lumen_invoke` copies at most 31 ID bytes;
   don't presume a truncated prefix identifies the intended bundle.
2. Before attributing first windows, require independent proof that **each**
   peer is the same process instance the parent still tracks. A client
   claim, public ID or inherited environment value doesn't suffice. Until
   that check exists, clients remain window-only.
   If bindings or panel metadata require wire changes, use a new lockstep
   version. Update Glyph and its OS copy, both codecs, Lumen, panels, Setup,
   probes and all apps as [one cohort](../tools/build-desktop-packages.sh).
   Test old/old, new/new, mixed-version rejection in both directions before
   frames, malformed lengths and rollback as a cohort.
3. Keep the five-column status file for [vigictl](../user/bin/vigictl/main.c)
   and Monitor. Add any versioned freshness/attempt data separately in
   14.6F; don't append fields or manufacture keys for legacy history.

Run `python3 -B tools/test-app-lifecycle.py` from LoricaOS. The
[table-driven examples](../tools/test-app-lifecycle.py) use synthetic
observations, **not** real peer verification, waits or protocol tests.
For actual waits use [`test-session-lifetime.py`](../tools/test-session-lifetime.py)
and the [document control](../tools/document_guest.py). The parent-first
case verifies continued editing and absence of an incorrect attributed
wait. Only a separate `--trace-adoption` build observes the final PID 1
wait directly. D3 still needs
Monitor integration and the [service copy control](../tools/test-monitor.py)
alongside controlled app failures.

### Disposable controls

Build test media from **copies** of the Wave 3 development roots. Do not
modify a candidate or seed any of these changes in the distribution.
Each command starts its own diskless guest. `--captures DIR` retains logs
and the app probe's frames. Run the guests separately.

```sh
w=build/v2/wave3
python3 -B tools/test-session-lifetime.py "$w/candidate/desktop.iso"
python3 -B tools/test-session-lifetime.py "$w/trace/desktop.iso" --trace-adoption
python3 -B tools/test-session-lifetime.py "$w/app-final/desktop.iso" --app-probe
python3 -B tools/test-session-lifetime.py "$w/no-display/desktop.iso" --broken-display
```

- `trace`: compile only the test copy of Vigil with
  `-DVIGIL_TRACE_UNMANAGED_WAITS`. The trace records a PID at the actual
  wait, not status, application or user. Match the PID of the Editor
  already launched by Files. This must not turn it into a managed service.
- `app-final`: compile [`session-window-probe.c`](../tools/session-window-probe.c)
  with the same musl toolchain, SDK headers and `-lglyph` as the clients.
  Use `/apps/windowprobe/windowprobe`, a two-line `app.ini` containing
  `name=Window Probe` and `exec=windowprobe`, and the plain `service`
  policy. Replace the Calculator executable with the guest's `false` and
  omit the Editor executable. Require one first frame for two same-title
  windows, two distinct failed Calculator waits with no first frame, a
  changing and dismissible Error Viewer and a failed Files opener with
  no child. Inspect the captured rows; a changed pixel isn't a diagnosis.
- `no-display`: substitute the guest's `true` for `/bin/lumen`. Even a
  zero exit must not be counted as a reviewed sign-out. After the first
  autologin, five manual attempts should exhaust the greeter allowance.
