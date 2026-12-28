# Local NVIDIA firmware boot image

Use a local x86-64 Aegis build with `CONFIG_NVIDIA_FIRMWARE=y` and a
matching, page-padded firmware bundle prepared with the kernel's tools.
The bundle must be a nonempty file whose length is a multiple of 4096.

```sh
export LOCAL_KERNEL=/absolute/path/to/aegis-stripped.elf
export LOCAL_KERNEL_SHA256="$(sha256sum "$LOCAL_KERNEL" | cut -d' ' -f1)"
make desktop-nvidia-iso NVIDIA_FW=/absolute/path/to/payload.fw
```

The output is `build/loricaos-desktop-nvidia.iso`. The live menu and kernel
command lines stay the same. Each entry loads the root filesystem, installer
image, Wi-Fi firmware and `/boot/nvidia.fw`, in that order. The pinned
`IWL_FW` input is required to keep the NVIDIA bundle in the fourth slot.
The builder hashes the staged copy of each module before preparing Limine.

The [transformer GPU image](transformer.md#rtx-5070-projections) also uses
this fourth module, with the dedicated inference kernel. The installed ESP, recovery
image and factory filesystem do not carry the bundle. Use `make desktop-iso`
for the ordinary desktop image. Run `bash tools/test-boot-integrity.sh` to
check module order and compare the live entries with and without the bundle.
