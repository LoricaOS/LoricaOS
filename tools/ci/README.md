# Reproducing the CI preview

The [workflow](../../.github/workflows/build.yml) selects the dependency set
from the checked-out OS source. A branch build with `PRERELEASE` uses the
same checks as an alpha tag. Every platform still builds and runs its tests.
The Pi 5 job checks compilation only.

- [check-alpha.py](../check-alpha.py) verifies all 24 peeled tag commits,
  every app's SDK declaration, the protocol after applying the desktop
  patches, generated workflows and the 16 app replays. The original alpha
  Aegis tag is historical. [aegis](aegis) pins the newer commit, version and
  prerelease required by the running system.
- The dependency job builds the full x86 and ARM64 kernels and a separate
  PVH kernel from that commit. It compares them with [kernels.sha256](kernels.sha256).
  The image jobs verify the input transfer and the staged ELF on each use.
  The x86 release identity records the kernel as local. PVH needs the same
  login-scope support as the ISO kernel.
- The x86 image uses all 18 [preview payload fingerprints](components.list)
  in the same order as the distribution inventory. It also verifies the SDK,
  manifests, dependencies, capabilities, fonts, file ownership and desktop
  meta-package. The ARM64 build uses the same sources with its own ELF checks.

## Local x86 run

Start in a clean checkout with the [build prerequisites](../../README.md#build).
Use Ubuntu 24.04 x86-64, `gcc-13=13.3.0-6ubuntu2~24.04.2`, binutils, GCC 14 for
Aegis, the AArch64 GNU cross toolchain, Python with kconfiglib 14.1.0, QEMU
and Rust 1.93.1 with the musl target. The x86 ELF files include the full
Ubuntu GCC revision in `.comment`, which is covered by the payload lock.
Use the same `SOURCE_DATE_EPOCH` for comparisons. It defaults to the OS
commit timestamp. Match the runner's host libraries too. TinySSH statically
links Ubuntu's musl (`1.2.4-2`), and the indexed media use the distribution
LZ4 encoder (`liblz4-1` version `1.9.4-1build1.1`).

```bash
set -euo pipefail
work=$(mktemp -d)
bash tools/ci/prepare-inputs.sh "$work/inputs"
export COMPONENT_ROOT="$work/inputs/sources"
export PREVIEW_KERNEL_DIR="$work/inputs/kernels"
export PREVIEW_PACKAGES="$work/packages"
export CXX_TOOLCHAIN_PREFIX="$work/cxx" CXX_TOOLCHAIN_CACHE="$work/xtc"
make -j"$(nproc)" build-musl build/ffmpeg-install/lib/libavformat.a
OUT="$PREVIEW_PACKAGES" bash tools/build-desktop-packages.sh x86_64 image
make test desktop-test
python3 -B tools/test-musl-aegis.py references/musl-1.2.5.tar.gz
bash tools/test-determinism.sh
```

The tested images are `build/desktop-preview/desktop.iso`,
`build/loricaos-server.iso` and `build/loricaos-test.iso`.
Use a fresh working directory for a distribution build. Removing
`PRERELEASE` requires published kernel hashes, matching component releases
and a passing `desktop-cohort.py --check-protocol`. Preview hashes stay out
of the release locks. Review source and toolchain changes before updating
fingerprints. The build never relocks its own output.
