# Automatic login

LoricaOS boots to the **bastion** greeter (login screen) by default. A user who
wants their machine to skip the greeter and start a desktop session
automatically can opt into **autologin**.

## The mechanism

Autologin is driven by a single file:

```
/etc/aegis/autologin
```

It contains one line: the **username** to log in automatically, with no
password. On the first graphical launch of a boot, Bastion can establish
that user's session directly and launch the compositor. In the
[14.3 development pair](v2-sessions.md#vigil-policy), Vigil's `greeter`
policy passes `--boot` only once. A sign-out or a restart of the service
starts a fresh manual greeter, even if the file remains present.

Bastion holds the `AUTH`/`SETUID` capabilities, so it binds the identity itself;
the file names *who*, not a credential. If the named user isn't in
`/etc/passwd`, bastion falls back to the normal greeter.

## Enabling it (installed systems)

In the development preview, **Settings → Account → Automatic login** reports
the current policy and can request that it be turned off. The system setter
can only enable the literal `root` account. On systems with a named first
account and no `root` entry, Settings does not offer to enable it. To set
a specific account manually:

```sh
echo alice > /etc/aegis/autologin      # as admin/root
```

Remove the file (or use Settings) to go back to the greeter.

> **Security note:** autologin means *anyone with physical access* boots
> straight into that user's session with no password. It is off by default and
> should stay off on shared or portable machines.

## Installed systems always start at the greeter

A fresh install **never inherits** autologin, even if the media it was installed
from had it enabled:

- `tools/build-install-media.py` removes `/etc/aegis/autologin` and the
  installers from a separate factory image before the ISO is assembled.
  Setup never copies the running live filesystem.
- For older images, `remove_installers_if_installed()` in `user/bin/vigil/main.c`
  also removes the file on the first installed boot if installers are still
  present. Autologin configured **later** persists normally.

So: **the live ISO autologins; an installed system forces the greeter until the
owner opts in.**

### The shipped live ISO autologins

`make desktop-iso` bakes `/etc/aegis/autologin=live` into its rootfs
(`AUTOLOGIN=live` in the `$(ROOTFS_DESKTOP)` recipe), so booting the live media
goes straight to the desktop — no login on a "try it" boot. The `live` user is
uid 0 and ephemeral (the live rootfs is RAM-only), which is the norm for live
media. The installation template omits that file, so the installed system
presents the greeter. `bastion` still prints
`[BASTION] greeter ready` before auto-logging in, so `make test` / `ostest`
(which key on that marker) are unaffected.

## Developer / boot-profiling ISO

`make desktop-dev-iso` builds a **non-shipped** desktop ISO for boot profiling:

- bakes `/etc/aegis/autologin=live` into its rootfs (`AUTOLOGIN=live` →
  `tools/assemble-desktop-rootfs.sh`), so it drives all the way to the desktop
  unattended, and
- boots **non-quiet** (`dev` mode in `tools/gen-limine-conf.sh`) so vigil's
  `[UBOOT] <ms> <phase>` timeline and service logs reach the serial console.

Both images use the same installation template policy.
