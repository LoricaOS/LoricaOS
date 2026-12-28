#!/usr/bin/env bash
# Host integration check for the signed release and installed kernel slots.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"
tmp="$(mktemp -d)"; server_pid=""
cleanup() {
    [[ -z "$server_pid" ]] || kill "$server_pid" 2>/dev/null || true
    rm -rf "$tmp"
}
trap cleanup EXIT

# The slot check needs neither chroot nor a package repository. Exercise the
# production ELF loader, including padding the staged kernel to its ESP size.
${HOSTCC:-cc} -O2 -Wall -Wextra -Werror -DHOST_SELFTEST \
    -o "$tmp/update-slots" user/bin/lorica-update/main.c
if [[ ${1:-} == --slots-only ]]; then
    [[ $# == 3 ]] || { echo 'usage: --slots-only disk.img staged-kernel.elf' >&2; exit 2; }
    "$tmp/update-slots" "$2" "$3"
    exit 0
fi
dd if=build/esp-server.img of="$tmp/disk.img" bs=512 seek=2048 status=none

version="$(cat VERSION)"
port="${UPDATE_TEST_PORT:-18081}"
pkg="build/pkgs/loricaos-release_${version}_x86_64.hpkg"
repo="$tmp/repo"; root="$tmp/root"
mkdir -p "$repo/dists/stable/main/binary-x86_64" "$repo/pool" \
         "$root/bin" "$root/lib" "$root/etc/herald" "$root/etc/aegis/herald" \
         "$root/etc/aegis/update"
cp "$pkg" "$repo/pool/"
pkg_sha="$(sha256sum "$pkg" | cut -d' ' -f1)"
printf 'Package: loricaos-release\nVersion: %s\nArchitecture: x86_64\nFilename: pool/%s\nSHA256: %s\nDisplay-Name: LoricaOS System Release\n\n' \
    "$version" "$(basename "$pkg")" "$pkg_sha" \
    > "$repo/dists/stable/main/binary-x86_64/Packages"
packages="$repo/dists/stable/main/binary-x86_64/Packages"
packages_sha="$(sha256sum "$packages" | cut -d' ' -f1)"
printf 'Suite: stable\nSHA256:\n %s %s main/binary-x86_64/Packages\n' \
    "$packages_sha" "$(stat -c %s "$packages")" > "$repo/dists/stable/Release"
key="${HERALD_KEY:-tools/herald-keys/herald.key}"
[[ -f "$key" ]] || key=build/herald-keys/herald-dev.key
openssl dgst -sha256 -sign "$key" -out "$repo/dists/stable/Release.sig" \
    "$repo/dists/stable/Release"

cp user/bin/herald/herald.elf "$root/bin/herald"
cp build/curl/curl "$root/bin/curl"
cp build/musl-dynamic/usr/lib/libc.so "$root/lib/ld-musl-x86_64.so.1"
printf 'http://127.0.0.1:%s stable main\n' "$port" > "$root/etc/herald/sources.list"
printf 'loricaos-release\t0.0.0\t\told\n' > "$root/etc/aegis/herald/db"
# The installed image already has a release record and a staged kernel.
# Check that rollback restores these files together with the package DB.
printf 'NAME=LoricaOS\nVERSION=0.0.0\nKERNEL_VERSION=previous\n' > "$tmp/old-release"
cp "$tmp/old-release" "$root/etc/lorica-release"
printf 'previous\n' > "$root/etc/aegis/update/kernel-version"
printf 'previous payload\n' > "$root/etc/aegis/update/aegis.elf"

# Even an elevated read command must ignore attacker-writable legacy recovery.
mkdir -p "$root/var/lib/herald/transaction/backup/bin"
printf original > "$root/bin/victim"
printf 'applying\n' > "$root/var/lib/herald/transaction/state"
printf 'R\tbin/victim\n' > "$root/var/lib/herald/transaction/journal"
printf forged > "$root/var/lib/herald/transaction/backup/bin/victim"
chroot "$root" /bin/herald list
test "$(cat "$root/bin/victim")" = original

# A signed app still installs and removes using the protected ownership list.
app="$tmp/app"
mkdir -p "$app/apps/herald-probe"
printf 'id=herald-probe\nname=Probe\nversion=1\nexec=herald-probe\n' > "$app/manifest"
printf payload > "$app/apps/herald-probe/herald-probe"
HERALD_KEY="$key" bash tools/herald-pack.sh "$app" "$root/probe.hpkg"
chroot "$root" /bin/herald install /probe.hpkg
grep -Fxq apps/herald-probe/herald-probe "$root/etc/aegis/herald/owners/herald-probe.list"
chroot "$root" /bin/herald remove herald-probe
test ! -e "$root/apps/herald-probe/herald-probe"
test ! -e "$root/etc/aegis/herald/owners/herald-probe.list"

# An old signed update must fail before applying a marker the new client ignores.
legacy="$tmp/legacy"
mkdir -p "$legacy/apps" "$legacy/var/lib/lorica-update"
printf 'id=legacy-update\nname=Legacy Update\nversion=1\nclass=system\n' > "$legacy/manifest"
printf pending > "$legacy/var/lib/lorica-update/pending"
HERALD_KEY="$key" bash tools/herald-pack.sh "$legacy" "$root/legacy.hpkg"
if chroot "$root" /bin/herald install /legacy.hpkg; then
    echo 'legacy system update was accepted' >&2; exit 1
fi
test ! -e "$root/var/lib/lorica-update/pending"
test ! -e "$root/etc/aegis/herald/transaction"

python3 -m http.server "$port" -d "$repo" >"$tmp/http.log" 2>&1 & server_pid=$!
for _ in 1 2 3 4 5; do
    curl -sf "http://127.0.0.1:$port/dists/stable/Release" >/dev/null && break
    sleep .1
done
chroot "$root" /bin/herald sync
chroot "$root" /bin/herald upgrade
grep -Fq pending-kernel "$root/etc/aegis/herald/transaction/state"
grep -Fq etc/lorica-release "$root/etc/aegis/herald/owners/loricaos-release.list"
chroot "$root" /bin/herald recover rollback
grep -Fq $'loricaos-release\t0.0.0' "$root/etc/aegis/herald/db"
cmp "$tmp/old-release" "$root/etc/lorica-release"
grep -Fxq previous "$root/etc/aegis/update/kernel-version"
grep -Fxq 'previous payload' "$root/etc/aegis/update/aegis.elf"
test ! -e "$root/etc/aegis/update/pending"
test ! -e "$root/etc/aegis/herald/transaction"

chroot "$root" /bin/herald upgrade
"$tmp/update-slots" "$tmp/disk.img" "$root/etc/aegis/update/aegis.elf"
chroot "$root" /bin/herald recover complete
grep -Fq $'loricaos-release\t'"$version" "$root/etc/aegis/herald/db"
cmp build/aegis-stripped.elf "$root/etc/aegis/update/aegis.elf"
cmp build/kernel-version "$root/etc/aegis/update/kernel-version"
cmp build/lorica-release "$root/etc/lorica-release"
grep -Fq "VERSION=$version" "$root/etc/lorica-release"
test ! -e "$root/etc/aegis/herald/transaction"
test ! -e "$root/etc/aegis/update/pending"
echo "system update integration: PASS"
