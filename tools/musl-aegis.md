# musl 1.2.5 Aegis launch migration

Patch/helper version: `musl-1.2.5-aegis-spawn-1`.

`build-musl.sh` (x86-64) and `build-arm64-userland.sh` (ARM64) use the same
helper to verify the musl **1.2.5** release tarball against SHA256
`a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4`.
`patch-musl-aegis.py` accepts only exact upstream file hashes or its own exact
patched output. Unexpected source fails; it does not fall back to a fuzzy
patch. The helper also retains the existing resolver `CLOCK_MONOTONIC` fix.

## Contract

Aegis independent fork/vfork children have empty capability tables before exec.
They can duplicate/close inherited descriptors and exec, but cannot open files
or write a status pipe. Vigil therefore opens quiet-mode `/dev/null` in the
authorized parent, checks child dup/close operations, and closes its temporary
descriptor in the parent on success or fork failure.

Upstream musl 1.2.5 `posix_spawn` retries the error-pipe write indefinitely when
the child gets `ENOCAP`, while the `CLONE_VFORK` parent is suspended. The Aegis
patch instead initializes a shared error field to zero and release-stores a
positive errno before `_exit(127)` on pre-exec failure. The parent acquire-loads
the field after `__clone` returns, reaps reported failures (retrying `EINTR`),
and publishes the pid only for success. Clone errors remain `-pid`.

This **Aegis-specific** recipe relies on the kernel suspending the parent until
the child's shared VM is detached or the child is a zombie, and on exec
detaching the VM before waking the parent. It preserves file-action order,
signal handling, cancellation state, and the abort lock. No capability is
granted to the child. `posix_spawn_file_actions_addopen` can register an action
but the spawn honestly returns `ENOCAP` (`EPERM` in the current ABI) when that
pre-exec open is attempted. Unsupported file actions are not emulated in the
parent, which would change ordering and authority semantics.

A successfully exec'd program exiting 127, or a death after exec's point of no
return, is a **child outcome**, not a spawn error. Neither is inferred from
`waitpid` status.

## Rebuild scope

Each build stamp covers its builder, the shared patch helper and the absolute
installation path. The ARM64 stamp also includes the cross compiler and its
`libgcc` path. A missing or stale stamp triggers a fresh extraction into a
separate build directory for each architecture. Both builders ignore extracted
trees in `references/` and write their stamps only after installation and
wrapper generation succeed.

**Replacing `libc.so` does not fix statically linked programs.** The ARM64
builder relinks the requested programs against the patched static libc. Rebuild
any other static binaries, prebuilt components and independent toolchains
separately. Dynamic executables must load the rebuilt guest libc.

## Focused validation

From the repository root:

```sh
sh tools/test-vigil-launch.sh
sh tools/test-vigil-diagnostics.sh
python3 -B tools/test-musl-aegis.py references/musl-1.2.5.tar.gz
cc -fsyntax-only -Wall -Wextra -Werror user/bin/vforkstress/main.c
bash -n tools/build-musl.sh
bash -n tools/build-arm64-userland.sh
```

The musl host model compiles the actual patched source with mock clone/exec and
strict child syscalls. It covers exact source/idempotence/rejection, clone
failure, `EBADF`, `ENOENT`, `ENOCAP`, ordered actions on caller-owned descriptors,
target exit 127, post-PONR death, error-child reaping with `EINTR`, restored
cancellation/signal masks and abort-lock release. It also runs both builders
with stubbed toolchains and downloads to check cache invalidation, patch
outputs and checksum rejection. The host checks cannot verify the kernel's
VM or scheduling behavior.

Run `make migration-test` to boot the server with `vfork_stress` enabled.
The executable performs 400 successful spawns
and 400 exact `EBADF` failures, plus missing-executable, unprivileged addopen and
self-exec exit-127 checks. Every case checks for no remaining children. Only
the verified full run emits `[VFORKSTRESS] OK 400/400`; a hang must be caught by
the external VM timeout. Validate normal quiet boot/service launch too.
