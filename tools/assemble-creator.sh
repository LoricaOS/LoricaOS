#!/usr/bin/env bash
# Run from the OS source root, after the package cohort has been verified.
set -euo pipefail
source "$(dirname "$0")/build-env.sh"
packages=${1:?directory from build-desktop-packages.sh x86_64 image}
export STRIP=${STRIP_TOOL:-${STRIP:-strip}}
dest="$PWD/build/creator"
version=$(cat GLYPH_VERSION)
scratch=$(mktemp -d "$dest/stage.XXXXXXXX")
trap 'rm -rf "$scratch"' EXIT
tar xzf "$packages/glyph-$version.tar.gz" -C "$scratch"
export SDK="$scratch/glyph-$version"
export DEPS=${CREATOR_DEPS:-$dest/deps}
if [[ -z ${CREATOR_DEPS:-} ]]; then
    bash tools/build-creator-deps.sh
fi
bash tools/stage-creator.sh "$dest/desktop-overlay"
