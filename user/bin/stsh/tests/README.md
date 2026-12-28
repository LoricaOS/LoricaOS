# Independent-child shell regressions

Run from the repository root:

```sh
python3 user/bin/stsh/tests/host.py
```

Or run `make -C user/bin/stsh host-test`. The suite compiles temporary host
executables with `cc` (`CC` can override it); it does not execute Aegis syscall
numbers on the host. A simulated kernel exercises the real `caps PID` and
`sandbox` builtins, checking the 64-slot query and spawn mask, individual
rights, unused slots, error handling and argument validation. Authentication
and kernel enforcement still require a guest.

The host shim marks old fork images as capless and rejects their
`open`/`read`/`write`/`fopen`/`access` calls. It records a violation in the
test's temporary directory so a successful later pipeline stage cannot hide
it. A successful exec creates an independent image. The `caps` test builtin
also rejects execution in the old fork image.
The stsh shim makes `dup` fail to exercise the ARM64 descriptor path.
Failure injection covers fork/pipe/dup2 failures, interrupted/short/zero writes,
and pipeline cleanup. The suite checks all 100 pipeline outputs in order
under a 16-descriptor host limit.
This is regression evidence, **not a replacement for kernel policy tests**.

## Rules under test

- The authorized parent expands and prepares redirects in lexical order,
  including every repeated open and its side effects. A failure prevents later
  redirect expansion/open effects. Descriptor duplication snapshots its source
  at that point: `2>&1 >out` differs from `>out 2>&1`.
- External, foreground, background, builtin, and function commands share that
  preparation rule. Parent descriptors are restored after builtin errors.
  Output failures set a failing status before the next command runs. A bare
  `exec` with redirects deliberately keeps its new descriptors.
  Saved descriptors are strictly above 2 and close on exec. Originally closed
  standard descriptors are restored by closing them. The host-only `caps`
  fixture closes them and checks for `EBADF` inside stsh, before a new
  process can reopen them.
  `command` retains its explicit function bypass through preparation and
  bootstrap, including inside same-name function wrappers.
- `command -v`, `type`, `exec` and external commands use the same PATH order,
  skipping empty components and trying `/apps/NAME/NAME` last. The host test
  redirects the app root to its temporary directory at compile time. Execution
  tries later candidates even if an earlier executable cannot load.
- Heredoc bodies remain literal. Their opening-line suffixes (redirects,
  pipelines, background markers) are not discarded. Multiple documents retain
  order. At most 4000 body bytes can be prefetched into an Aegis pipe; larger
  documents fail explicitly instead of silently truncating or using a tempfile
  or capless writer. Short/interrupted writes are handled.
- Subshells, substitutions, and builtin/function pipeline/background stages
  exec a fresh `/bin/stsh` before interpreting anything. Their supported local
  variables, function tokens, `$0`, positional parameters (including empty and
  quoted values), and previous status survive. Parent state stays independent.
  stsh currently stores all variables in one environment store; this migration
  preserves that existing behavior, not a new exported/local distinction.
- Unsupported builtin arguments and failed variable updates return errors.
  Overlong or binary input to `read`, scripts and command substitutions
  cannot silently supply a truncated value or execute a command prefix.
  Substitutions drain the writer and strip trailing newlines. A command that
  produces valid output and exits nonzero can still contribute that output.
- Replacing a function leaves existing calls free to finish using the old
  definition. The host shim counts live shell allocations across 2,048 prompts
  to check that ordinary and self-replacing functions release their old bodies.
- `while` and `until` reject missing or empty clauses before entering the loop.
  A `while read` test checks the final record in a 1,000,001-line input stream.
- Stray `break` and `continue` fail without affecting later prompts. Positive
  counts stop at the outermost active loop, including calls through functions
  and sourced scripts. An `if` condition can return or leave a loop without
  running either branch. Skipped branches preserve the selected exit status.
- A real host PTY verifies that Ctrl-C interrupts interactive subshells,
  captures, nested state jobs, and captures inside stdin-redirected functions
  without killing the shell. Status 130 and terminal ownership restoration are
  checked after each interruption. A private close-on-exec controlling
  descriptor keeps job control independent of temporary stdin redirects;
  fork children explicitly close it before exec.
  When `getpgid` returns `ENOSYS`, the shell and command share a group.
  Ctrl-C still interrupts the command and leaves the shell running.
- Child pre-exec failures use status 125 (setup) or 127 (exec), never diagnostic
  writes. The parent reports these statuses, including when reaping background
  jobs. Ordinary commands can return the same statuses, so diagnostics explicitly
  do not pretend to distinguish them from bootstrap/exec failure.

## State bootstrap v1

`/bin/stsh --state-v1 PAYLOAD` accepts a NUL-free, decimal-length-prefixed
record stream. It is data, never generated shell source:

1. `STSH1` string and previous status (0..255).
2. Variable count and `KEY=VALUE` strings (existing `ENV_MAX`, 255 bytes each).
3. `$0`, parameter count, and parameter strings (existing `MAX_PARAMS`).
4. Function count (64 max), each function name (63 bytes max) and raw token
   stream (existing `MAX_TOKENS` bound).
5. Program token stream.

Each token carries a validated enum and length-prefixed raw word text; nonword
tokens require empty text. Counts, string lengths, duplicate/empty function
names, enums, version, and complete payload consumption are validated in a dry
pass before state is applied or interpreted. Allocations are bounded by the
same schema. The encoded payload including its terminating NUL is at most
65536 bytes; overflow is an explicit error, not partial state.

There is no filesystem handoff, inherited capability/admin cache, grant marker,
or “next fork” mechanism. Anyone can supply bootstrap data, but receives only
the ordinary fresh stsh policy subject to the kernel's caller ceiling.

## Required integration checks

The parent integration run must rebuild the actual LoricaOS userland and boot
an image using the matching independent-child kernel:

- Exercise these cases with real `/bin/stsh`, not an external `/bin/sh`.
- Confirm redirected commands, heredocs, subshells, substitutions, function and
  builtin pipelines work with genuinely capless fork children.
- Confirm interactive pipelines share a foreground group, terminal ownership
  is restored after completion, and Ctrl-C works through descriptor-scoped
  `tcsetpgrp`/`TIOCSPGRP` under baseline IPC-read. Noninteractive/fresh
  interpreters remain in their caller's job group.
- Confirm failed downstream setup terminates/reaps earlier pipeline stages
  using the parent's existing signal authority, with no widened policy.
- Check `admin herald ...` invokes the independently authenticated,
  fixed-allowlist `login --admin-exec /bin/herald -- ...` flow. Neither the
  shell prompt nor the command claims an inherited administrative session.
- Check the in-tree minimal fallback shell separately if that image builds it.

Some images fetch a static external `/bin/sh` artifact. Editing stsh and the
in-tree fallback does **not** rebuild or migrate that artifact's libc, fork,
redirection, substitution, or session behavior. It needs its own upstream
migration/rebuild; do not compensate with inherited authority or kernel grants.
