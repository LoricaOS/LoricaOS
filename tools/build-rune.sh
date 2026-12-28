#!/bin/bash
# build-rune.sh — Build rune text editor as a static x86-64 binary.
#
# Output: build/rune (ET_EXEC, statically linked, musl)
#
# Must run on Linux with Rust + musl target installed.
# Install musl target: rustup target add x86_64-unknown-linux-musl

set -euo pipefail
source "$(dirname "$0")/build-env.sh"

# Rune 1.8.0. Its published static PIE is not the non-PIE binary we need.
revision=3a037d605776b3a74a0ca435f49a94cb8ceeeda4
digest=bc59ceeeecc3a3ddf364bc6a3608d7797ef18c2c42dbe761f254f5d29368202c
archive="references/rune-$revision.tar.gz"
mkdir -p references build
RUNE_SRC=$(mktemp -d build/rune-source.XXXXXX)
trap 'rm -rf "$RUNE_SRC"' EXIT
if [[ ! -f $archive ]]; then
    curl -fsSL --retry 2 "https://codeload.github.com/exec/rune/tar.gz/$revision" -o "$RUNE_SRC/download"
    mv "$RUNE_SRC/download" "$archive"
fi
echo "$digest  $archive" | sha256sum -c -
tar xzf "$archive" --strip-components=1 -C "$RUNE_SRC"

# Build as non-PIE static binary (ET_EXEC for Aegis ELF loader compatibility)
echo "[rune] building for x86_64-unknown-linux-musl (static, non-PIE)..."
# Size-optimized release: opt-level=z (size), fat LTO + 1 codegen unit (cross-
# crate dead-code elim), panic=abort (drops unwinding tables/landing pads —
# Aegis doesn't catch_unwind). Overrides the repo's [profile.release] via env so
# the external rune checkout needs no patching. Shrinks the static musl binary
# substantially (~5.9 MiB -> ~3 MiB) at a small runtime-speed cost — fine for an
# editor, and rune is the single biggest file in the rootfs.
# Panic locations include absolute filenames. Map the checkout first, then
# the more specific random extraction directory (rustc uses the last match).
# Cargo's encoded form preserves paths containing whitespace.
flags=(
    -C target-feature=+crt-static -C relocation-model=static
    -C link-arg=-Wl,--build-id=none
    "--remap-path-prefix=$(pwd -P)=/usr/src/loricaos"
    "--remap-path-prefix=$(realpath "$RUNE_SRC")=/usr/src/rune"
    "--remap-path-prefix=$(realpath "${CARGO_HOME:-$HOME/.cargo}")=/usr/src/cargo"
)
printf -v CARGO_ENCODED_RUSTFLAGS '%s\037' "${flags[@]}"
export CARGO_ENCODED_RUSTFLAGS=${CARGO_ENCODED_RUSTFLAGS%?}
CARGO_PROFILE_RELEASE_OPT_LEVEL=z \
CARGO_PROFILE_RELEASE_LTO=true \
CARGO_PROFILE_RELEASE_CODEGEN_UNITS=1 \
CARGO_PROFILE_RELEASE_PANIC=abort \
    cargo build --locked --manifest-path "$RUNE_SRC/Cargo.toml" --target-dir build/rune-target \
        --release --target x86_64-unknown-linux-musl

cp build/rune-target/x86_64-unknown-linux-musl/release/rune build/rune
