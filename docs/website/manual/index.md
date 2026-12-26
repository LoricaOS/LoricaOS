# LoricaOS Docs

<div class="start" markdown>

**LoricaOS 1.6.2 · x86-64**

## Start with a live session.

Run the desktop in your browser or boot the desktop or server ISO
in an offline virtual machine. No disk installation required.

[Boot 1.6.2 in browser](https://loricaos.org/try/?version=1.6.2){ .md-button .md-button--primary }
[Use QEMU](getting-started.md){ .md-button }

</div>

!!! warning "Experimental software"
    Use a disposable VM. Keep the guest off untrusted networks and don't
    enter secrets or store important files. The kernel and drivers are
    still under development. The v2 preview is not the public release.

## Find your way around

- [Getting started](getting-started.md) — download, verify and boot a live ISO.
- [Desktop](desktop.md) — explore Lumen, the dock, the terminal and native apps.
- [Packages](packages.md) — understand the Herald package format and signed indexes.
- [Security model](security-model.md) — learn why user ID 0 grants no special authority.

## Work on LoricaOS

The OS and its kernel, Aegis, have separate versions. Some of this manual
describes work in progress. A driver or build target doesn't establish
support for a device on the published OS.

- [Architecture](architecture.md) — how the repositories fit together.
- [Build from source](building.md) — the image factory and its inputs.
- [Aegis kernel](kernel.md) and [configuration](configuration.md) — boot, drivers and build options.
- [Reference](reference.md) — system calls, capabilities and configuration files.

[Community downloads](https://loricaos.org/#download) · [Source code](https://github.com/LoricaOS)
