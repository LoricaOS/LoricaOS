#!/usr/bin/env bash
# Prepare one immutable set of sources for the image jobs. Never mix a
# prerelease desktop with the published package lock or a moving branch.
set -euo pipefail
cd "$(dirname "$0")/../.."
source tools/build-env.sh
out=${1:?usage: prepare-inputs.sh NEW_DIRECTORY}
mkdir "$out"
out=$(realpath "$out")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=$out/sources
mkdir "$src"
desktop=$(python3 tools/desktop_packages.py list)

# Fetch a tag by its exact ref, even when a branch has the same name.
checkout() {
    local repo=$1 ref=$2 dir=$3
    git init -q "$dir"
    git -C "$dir" fetch -q --no-tags --depth=1 "https://github.com/LoricaOS/$repo.git" "$ref"
    git -C "$dir" checkout -q --detach FETCH_HEAD
    echo "$repo $(git -C "$dir" rev-parse HEAD)"
}

if [[ -f PRERELEASE ]]; then
    # Checks all peeled tag commits, SDK declarations, the handoff-adjusted
    # wire header, generated workflows and replay of the original app archives.
    python3 -B tools/check-alpha.py "$work/tagged"
    for repo in glyph $desktop; do mv "$work/tagged/$repo" "$src/"; done
    # The historical alpha tag above is for source verification only.
    # Current images require the subsequent Aegis security and login fixes.
    read -r commit version suffix < tools/ci/aegis
    [[ $commit =~ ^[0-9a-f]{40}$ && $suffix =~ ^alpha\.[1-9][0-9]*$ ]]
    checkout Aegis "$commit" "$work/aegis"
    test "$(git -C "$work/aegis" rev-parse HEAD)" = "$commit"
    test "$(cat "$work/aegis/PRERELEASE")" = "$suffix"
    test "$(cat "$work/aegis/VERSION")" = "$version"
    cmp MICROVM_KERNEL_VERSION "$work/aegis/VERSION"
else
    checkout Aegis "refs/tags/v$(cat KERNEL_VERSION)" "$work/aegis"
    checkout glyph "refs/tags/v$(cat GLYPH_VERSION)" "$src/glyph"
    while read -r repo version _; do
        [[ -n $repo && $repo != \#* ]] || continue
        checkout "$repo" "refs/tags/v$version" "$src/$repo"
        test "$(cat "$src/$repo/VERSION")" = "$version"
    done < tools/components.list
fi
cmp KERNEL_VERSION "$work/aegis/VERSION"
checkout coreutils "refs/tags/v$(cat COREUTILS_VERSION)" "$src/coreutils"
test "$(git -C "$src/coreutils" rev-parse HEAD)" = aefa60d5006958178e209e16d14ea8bfa6498827
git -C "$src/coreutils" apply "$PWD/docs/coreutils-pass10.patch"
{
    echo "Aegis $(git -C "$work/aegis" rev-parse HEAD)"
    for repo in coreutils glyph $desktop; do
        echo "$repo $(git -C "$src/$repo" rev-parse HEAD)"
    done
    sha256sum docs/coreutils-pass10.patch
} | tee "$out/sources.txt"

# The Pi build and the three preview ELFs must use the same Aegis tree.
git -C "$work/aegis" archive HEAD > "$out/aegis.tar"
if [[ -f PRERELEASE ]]; then
    mkdir "$out/kernels" "$work/microvm"
    tar -C "$work/microvm" -xf "$out/aegis.tar"
    x86=(CC=gcc-14 LD=ld OBJCOPY=objcopy NM=nm)
    (
        cd "$work/aegis"
        python3 tools/gen-config.py configs/full_defconfig
        make -j"$(nproc)" "${x86[@]}" dist
        make -j"$(nproc)" -f Makefile.arm64 dist
        cp build/aegis-stripped.elf "$out/kernels/aegis.elf"
        cp build/arm64/aegis-arm64-stripped.elf "$out/kernels/aegis-arm64.elf"
    )
    (
        cd "$work/microvm"
        python3 tools/gen-config.py configs/microvm_defconfig
        make -j"$(nproc)" "${x86[@]}" dist
        cp build/aegis-stripped.elf "$out/kernels/aegis-microvm.elf"
    )
    lock=$PWD/tools/ci/kernels.sha256
    (cd "$out/kernels" && sha256sum --strict -c "$lock")
fi
