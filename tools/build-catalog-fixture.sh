#!/usr/bin/env bash
# Give a COPY of a test image its own Chancery trust anchor and catalog.
# No network, production keys, source config changes or persistent private keys.
set -euo pipefail
cd "$(dirname "$0")/.."
out=$PWD/build/catalog-test
kernel=$(cat build/kernel-identity)
ch=${CH:-chancery}
pkgs=${CATALOG_PACKAGES:?Set CATALOG_PACKAGES to the x86_64 package directory}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
repo=$tmp/repo
mkdir -p "$repo" "$out"
case "${1:-server}" in
    server)
        profile=server
        source=build/rootfs-server.img
        python3 tools/desktop_packages.py check x86_64 "$pkgs" --extras --sources "${COMPONENT_ROOT:-/root}"
        python3 tools/desktop_packages.py release "$pkgs"
        ids=$(python3 tools/desktop_packages.py list --extras)
        ;;
    optional)
        profile=optional
        source=build/catalog-test/base.img
        # This guest already has the default desktop. Offer only the extras.
        ids=$(python3 -c 'import sys; sys.path.insert(0,"tools")
from desktop_packages import inventory
print(*sorted(inventory(True).keys() - inventory().keys()))')
        ;;
    sdk)
        profile=sdk
        source=build/catalog-test/base.img
        ids=milestone
        python3 tools/sdk_package.py "$pkgs/milestone.hpkg"
        ;;
    *) echo "usage: $0 [server|optional|sdk]" >&2; exit 2;;
esac
"$ch" -C "$repo" init --origin 'LoricaOS disposable test'
"$ch" -C "$repo" key --header > "$tmp/trusted_key.h"
for id in $ids; do "$ch" -C "$repo" add "$pkgs/$id.hpkg"; done
if [[ $profile == server ]]; then
    for id in desktop loricaos-release; do
        "$ch" -C "$repo" add "$pkgs/${id}_$(cat VERSION)_x86_64.hpkg"
    done
fi
"$ch" -C "$repo" publish

# Always link a new client with this run's PUBLIC header. The normal
# user/bin/herald/herald.elf and build/herald-keys stay untouched.
"${MAKE:-make}" -C user/bin/herald KEYDIR="$tmp" OUT="$tmp/herald"
printf 'file:///catalog stable main\n' > "$tmp/sources.list"
cp "$source" "$tmp/server.img"
truncate -s 120M "$tmp/server.img"
resize2fs "$tmp/server.img" 120M
(
    cd "$tmp"
    replacements=('herald /bin/herald' 'sources.list /etc/herald/sources.list')
    if [[ $profile == server ]]; then
        # Only the server upgrade test needs artificial older release records.
        printf 'loricaos-release\t0.0.0\t\tbuilt-in\n' > db
        printf '0.0.0\n' > version
        printf 'NAME=LoricaOS\nVERSION=0.0.0\nKERNEL_VERSION=%s\n' "$kernel" > release
        replacements+=('db /etc/aegis/herald/db' 'version /etc/lorica-version' 'release /etc/lorica-release')
    fi
    # Only the two public subtrees belong in the guest, never .chancery.
    {
        echo 'mkdir /catalog'
        find repo/dists repo/pool -type d -print | LC_ALL=C sort | while read -r d; do
            echo "mkdir /catalog/${d#repo/}"
        done
        find repo/dists repo/pool -type f -print | while read -r f; do
            echo "write $f /catalog/${f#repo/}"
        done
        for pair in "${replacements[@]}"; do
            echo "rm ${pair#* }"
            echo "write $pair"
        done
        echo 'sif /bin/herald mode 0100755'
    } > commands
    debugfs -w -f commands server.img >debug.log
    for pair in "${replacements[@]}"; do
        debugfs -R "dump ${pair#* } /dev/stdout" server.img | cmp - "${pair%% *}"
    done
    e2fsck -fn server.img
)
mv "$tmp/server.img" "$out/$profile.img"
