#!/usr/bin/env bash
# Fetch the Aegis kernel image LoricaOS is built against.
#
# An explicit LOCAL_KERNEL + LOCAL_KERNEL_SHA256 pair selects an unpublished
# x86-64 artifact instead. No local-mode failure falls back to a release.
# PREVIEW_KERNEL_DIR selects the separately pinned CI artifacts while a
# prerelease is in development. Neither override can supply a stable pin.
# Otherwise resolution order (verified against tools/kernel.sha256):
#   1. local cache  vendor/aegis[-arm64]-<version>.elf   (committed or pre-populated)
#   2. download     <release URL>/v<version>/aegis[-arm64].elf
#
# The kernel is a versioned ARTIFACT — LoricaOS does not build it. OS and kernel
# versions move independently; this is the single point that couples them.
#
# The 3rd arg (or $ARCH) selects the arch: x86_64 (default) → aegis.elf,
# arm64/aarch64 → aegis-arm64.elf. Each arch is a separate release artifact.
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"

VER="${1:?usage: fetch-kernel.sh <version> <dest-path> [arch]}"
DEST="${2:?usage: fetch-kernel.sh <version> <dest-path> [arch]}"
ARCH="${3:-${ARCH:-x86_64}}"

case "$ARCH" in
    arm64|aarch64) SUFFIX="-arm64" ;;
    microvm) SUFFIX="-microvm" ;;   # PVH/virtio-mmio kernel for Firecracker et al.
    x86_64|amd64|"") SUFFIX="" ;;
    *) echo "[fetch-kernel] ERROR: unknown arch '$ARCH'" >&2; exit 1 ;;
esac

LOCAL_MODE=0
MACHINE_ID=3e00
if [[ -v PREVIEW_KERNEL_DIR ]]; then
    if [[ -v LOCAL_KERNEL || -v LOCAL_KERNEL_SHA256 ||
          $PREVIEW_KERNEL_DIR != /* || ! -s PRERELEASE ]]; then
        echo "[fetch-kernel] ERROR: invalid or conflicting preview kernel selection" >&2
        exit 1
    fi
    read -r revision version prerelease < tools/ci/aegis
    version_file=KERNEL_VERSION
    if [[ $SUFFIX == -microvm ]]; then version_file=MICROVM_KERNEL_VERSION; fi
    [[ $(cat PRERELEASE) =~ ^alpha\.[1-9][0-9]*$ && $revision =~ ^[0-9a-f]{40}$ &&
       $prerelease =~ ^alpha\.[1-9][0-9]*$ &&
       $VER == "$version" && $VER == "$(cat "$version_file")" ]] ||
        { echo "[fetch-kernel] ERROR: preview kernel version mismatch" >&2; exit 1; }
    LOCAL_MODE=1
    if [[ $SUFFIX == -arm64 ]]; then MACHINE_ID=b700; fi
    ASSET="aegis${SUFFIX}.elf"
    SOURCE="$PREVIEW_KERNEL_DIR/$ASSET"
    EXPECTED=$(awk -v asset="$ASSET" '$2 == asset {if (NF != 2) exit 1; print $1}' tools/ci/kernels.sha256)
    [[ -f $SOURCE && $EXPECTED =~ ^[0-9a-f]{64}$ ]] ||
        { echo "[fetch-kernel] ERROR: missing preview kernel or invalid pin for $ASSET" >&2; exit 1; }
elif [ "${LOCAL_KERNEL+x}" = x ] || [ "${LOCAL_KERNEL_SHA256+x}" = x ]; then
    LOCAL_MODE=1
    if [ -z "${LOCAL_KERNEL:-}" ] || [ -z "${LOCAL_KERNEL_SHA256:-}" ]; then
        echo "[fetch-kernel] ERROR: LOCAL_KERNEL and LOCAL_KERNEL_SHA256 must both be supplied and nonempty" >&2
        exit 1
    fi
    case "$ARCH" in
        x86_64|amd64|"") ;;
        *) echo "[fetch-kernel] ERROR: local kernels support only the normal x86_64 target" >&2; exit 1 ;;
    esac
    if [[ "$LOCAL_KERNEL" != /* ]] || [ ! -f "$LOCAL_KERNEL" ]; then
        echo "[fetch-kernel] ERROR: LOCAL_KERNEL must name an existing absolute file path" >&2
        exit 1
    fi
    if [[ ! "$LOCAL_KERNEL_SHA256" =~ ^[[:xdigit:]]{64}$ ]]; then
        echo "[fetch-kernel] ERROR: LOCAL_KERNEL_SHA256 must be a trusted 64-digit SHA-256" >&2
        exit 1
    fi
    SOURCE="$LOCAL_KERNEL"
    EXPECTED="$(printf '%s' "$LOCAL_KERNEL_SHA256" | tr 'A-F' 'a-f')"
else
    CACHE="vendor/aegis${SUFFIX}-${VER}.elf"
    URL="https://github.com/LoricaOS/Aegis/releases/download/v${VER}/aegis${SUFFIX}.elf"
    LOCK=tools/kernel.sha256
    ASSET="aegis${SUFFIX}.elf"
    EXPECTED="$(awk -v ver="$VER" -v asset="$ASSET" \
        '$1 == ver && $2 == asset { print $3; exit }' "$LOCK")"

    if [ -z "$EXPECTED" ]; then
        echo "[fetch-kernel] ERROR: no checksum for v$VER $ASSET in $LOCK" >&2
        exit 1
    fi

    mkdir -p vendor "$(dirname "$DEST")"

    if [ -f "$CACHE" ]; then
        echo "[fetch-kernel] using cached kernel $CACHE (v$VER)"
    else
        echo "[fetch-kernel] downloading Aegis kernel v$VER"
        echo "[fetch-kernel]   $URL"
        if ! curl -fsSL "$URL" -o "$CACHE.tmp"; then
            echo "[fetch-kernel] ERROR: could not fetch kernel v$VER" >&2
            echo "[fetch-kernel] (place it at $CACHE manually to build offline)" >&2
            rm -f "$CACHE.tmp"
            exit 1
        fi
        mv "$CACHE.tmp" "$CACHE"
    fi

    SOURCE="$CACHE"
fi

# Verify the bytes we will actually install, not a source that could change
# between verification and copying. Keep the temporary file beside DEST so the
# final rename is atomic. Failed verification leaves the old destination intact.
mkdir -p "$(dirname "$DEST")"
STAGED="$(mktemp "${DEST}.tmp.XXXXXX")"
PROVENANCE=""
trap 'rm -f "$STAGED"; [ -z "$PROVENANCE" ] || rm -f "$PROVENANCE"' EXIT
cp "$SOURCE" "$STAGED"
FOUND="$(sha256sum "$STAGED" | awk '{print $1}')"
if [ "$FOUND" != "$EXPECTED" ]; then
    echo "[fetch-kernel] ERROR: checksum mismatch for $SOURCE" >&2
    echo "[fetch-kernel] expected $EXPECTED" >&2
    echo "[fetch-kernel] found    $FOUND" >&2
    exit 1
fi

if [ "$LOCAL_MODE" = 1 ]; then
    # ELF64, little-endian, current version, EM_X86_64 (62) or EM_AARCH64 (183). This is a
    # practical architecture sanity check, not a full ELF loader/boot validator.
    IDENT="$(od -An -tx1 -N7 "$STAGED" | tr -d ' \n')"
    MACHINE="$(od -An -tx1 -j18 -N2 "$STAGED" | tr -d ' \n')"
    if [ "$IDENT" != 7f454c46020101 ] || [ "$MACHINE" != "$MACHINE_ID" ] || \
       [ "$(wc -c < "$STAGED")" -lt 64 ]; then
        echo "[fetch-kernel] ERROR: expected a little-endian $ARCH ELF64 image" >&2
        exit 1
    fi
    PROVENANCE="$(mktemp "$(dirname "$DEST")/.kernel-local.tmp.XXXXXX")"
    # On ARM64 this file travels on the ISO. Record the pinned revision,
    # never the temporary runner path, for all verified preview artifacts.
    origin=$SOURCE
    if [[ -v PREVIEW_KERNEL_DIR ]]; then origin="Aegis/$revision/$ASSET"; fi
    printf 'kind=local-unpublished\nsource=%s\nsha256=%s\n' "$origin" "$EXPECTED" > "$PROVENANCE"
    mv -f "$STAGED" "$DEST"
    rm -f "$(dirname "$DEST")/.kernel-version"
    mv -f "$PROVENANCE" "$(dirname "$DEST")/.kernel-local"
    echo "[fetch-kernel] verified LOCAL UNPUBLISHED kernel ($EXPECTED) -> $DEST"
else
    mv -f "$STAGED" "$DEST"
    echo "$VER" > "$(dirname "$DEST")/.kernel-version"
    rm -f "$(dirname "$DEST")/.kernel-local"
    echo "[fetch-kernel] verified $ASSET v$VER -> $DEST"
fi
