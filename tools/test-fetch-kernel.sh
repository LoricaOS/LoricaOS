#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
unset LOCAL_KERNEL LOCAL_KERNEL_SHA256
version=$(cat KERNEL_VERSION)
mkdir "$tmp/tools" "$tmp/vendor"
cp tools/fetch-kernel.sh tools/kernel.sha256 "$tmp/tools/"
cd "$tmp"
printf 'known fixture\n' > vendor/aegis-fixture.elf
sum=$(sha256sum vendor/aegis-fixture.elf)
printf '\nfixture aegis.elf %s\n' "${sum%% *}" >> tools/kernel.sha256
bash tools/fetch-kernel.sh fixture out.elf x86_64
cmp vendor/aegis-fixture.elf out.elf
reject() {
    printf 'wrong bytes\n' > "vendor/aegis-$1.elf"
    if bash tools/fetch-kernel.sh "$1" out.elf x86_64 > log 2>&1; then
        echo "accepted invalid release $1" >&2
        exit 1
    fi
    grep -Fq "[fetch-kernel] ERROR: $2" log || { cat log >&2; exit 1; }
    cmp vendor/aegis-fixture.elf out.elf
    printf 'fixture\n' | cmp - .kernel-version
}
reject "$version" "checksum mismatch for vendor/aegis-$version.elf"
reject unlisted "no checksum for vunlisted aegis.elf"
echo "fetch-kernel: verified cache, rejected mismatched and unpinned artifacts"
