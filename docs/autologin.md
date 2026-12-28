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
password. When bastion starts and finds this file, it establishes that user's
session directly and launches the compositor — no greeter, no password prompt.

Bastion holds the `AUTH`/`SETUID` capabilities, so it binds the identity itself;
the file names *who*, not a credential. If the named user isn't in
`/etc/passwd`, bastion falls back to the normal greeter.

## Enabling it (installed systems)

Use **Settings → Users → Automatic Login** and authorize the change.
Turning it off restores the greeter. The file is protected by Aegis, so
running a shell as uid 0 alone cannot change it.

> **Security note:** autologin means *anyone with physical access* boots
> straight into that user's session with no password. It is off by default and
> should stay off on shared or portable machines.

## Installation and the live desktop

`make desktop-iso` and `make desktop-dev-iso` set `AUTOLOGIN=live`. Bastion
reports that the greeter is ready and then opens the temporary live desktop.
The development image also prints service logs on the serial console.

The installer removes the live autologin file before writing the new account.
It removes the installer programs and policies from the in-memory filesystem
before copying it to disk. If cleanup fails, installation stops. Reboot from
the original live media to start a fresh installation after a late failure.

Vigil cannot modify these protected files. On installed boots it checks for
leftover installer programs before starting login. An owner who later enables
autologin in Settings keeps that choice on subsequent boots.
