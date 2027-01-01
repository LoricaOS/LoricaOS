# Building the x86 loader

LoricaOS uses the [Limine release source archive](https://github.com/limine-bootloader/limine/releases/tag/v12.5.2)
for the BIOS and x86-64 EFI stages. Keep `VERSION` and its SHA-256 in
sync with the version in `tools/limine/VERSION`. The build verifies the
source before extracting it. IA32 EFI and the ARM targets still use their
original pinned builds. [COPYING](COPYING) contains the upstream license.

From the repository root on x86-64 Linux, run

```sh
make -j8 build/limine-x86/BOOTX64.EFI
bash tools/test-boot-integrity.sh
python3 tools/test-boot-assets.py --host-check
bash tools/test-determinism.sh
```

The grouped make target builds the host install tool and the matching
loaders together. Use GNU make 4.3+, a host C compiler, GNU binutils,
GCC with freestanding 32-bit and 64-bit code generation, NASM, Git,
curl, tar and xz. For an offline build put the exact source archive in
`vendor/limine-src-v12.5.2.tar.xz` and provide the normal pinned binary
bundle too. `LIMINE_CROSS` sets a prefix for the target compiler and
binutils. The normal image recipe runs configuration enrollment and
optional signing after this step. Files in `build/limine-x86/` are inputs
to that recipe, never replacements for the signed files on a disk.

Both host utilities use the same `SOURCE_DATE_EPOCH` patch for the
hybrid ISO disk ID. Setup still generates unique IDs for installed disks.
The offline determinism test needs both pinned archives. It builds plain
and indexed media twice in separate directories with different umasks
and file creation order, then compares the filesystems, loader images,
installer modules and ISOs byte for byte.

## What runs during the menu

The default desktop entry still gives the keyboard a quiet 250 ms
window. On BIOS the loader measures the interval with a calibrated TSC
and keeps the BIOS tick counter as a fallback. On UEFI it polls the
existing keyboard, pointer and timer events in their normal order.
Calibration can overlap the timer. Neither path assumes a particular
QEMU clock frequency. The installed server keeps its three-second menu.

* Where memory and geometry permit, the loader fills a temporary cache
  for the current optical volume or a small GPT EFI system partition.
  It reads at most 32 MiB and polls between bounded operations. An I/O
  error discards the cache. A normal open handles uncached data.
* Once the whole volume is resident, the default entry can begin reading
  the first optical module or the installed kernel into its final buffer.
  Only a simple hashed file on the boot volume qualifies. The loader
  resumes the same BLAKE2b stream only for the identical URI, including
  digest, volume and allocation type. The regular open path still
  finalizes the digest, enforces the configuration policy and handles
  measurements. Entering the menu drops speculative work.
* BIOS on long-mode CPUs runs large complete blocks of the same upstream
  BLAKE2b implementation in 64-bit mode. The trampoline uses a separate
  identity map for low pointers. The 32-bit stream retains the final
  block, padding and verification. The source asserts the common state
  layout. The VBE driver reuses a single enumeration of available modes.

## Updating the patches

Apply `long-mode.patch` first and `uefi.patch` second to a clean release
tree. Check both the assembly transition and state layout on updates.
Rebuild the ISO and installed ESP from scratch. Exercise the keyboard
window, alternate entries, both kernel slots and standalone recovery
on BIOS and UEFI. Include low-memory boots, shortened and damaged
payloads, an exact multiple of the hash block size and a changed byte at
the end of a padded slot. The selected damaged entry must fail closed.
Check enrollment again after signing. A successful boot with a signed
file and firmware enforcement disabled only checks compatibility.

See [installation](../../docs/installation.md) for disk layout and
[boot measurements](../../docs/v2-boot-timing.md) for reproducible commands.
