#!/usr/bin/env bash
# Test image metadata and publishing separately without using real signing keys.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp"/{build,tools/herald-keys}
cp tools/{make-desktop-meta.sh,components.list,fetch-components.sh,relock-components.sh} "$tmp/tools/"
cp tools/herald-keys/trusted_key.h "$tmp/tools/herald-keys/"
cp VERSION "$tmp/"
cd "$tmp"
unset HERALD_KEY
version=$(cat VERSION)
db=build/desktop-overlay.db
script=tools/make-desktop-meta.sh
if bash "$script" --image 2>log; then exit 1; fi
grep -q 'missing component database' log
test ! -e "$db"
printf 'lumen\t1.0\t\ttest\n' > "$db"
check_db() {
    printf 'lumen\t1.0\t\ttest\nloricaos-release\t%s\t\tbuilt-in\ndesktop\t%s\t\t%s\n' \
        "$version" "$version" "$1" | cmp - "$db"
}
for pass in 1 2; do
    bash "$script" --image
    check_db built-in
done
if bash "$script" 2>log; then exit 1; fi
grep -q 'signing key .*not found' log
check_db built-in
if HERALD_KEY=missing bash "$script" --image 2>log; then exit 1; fi
grep -q 'signing key .*not found' log
check_db built-in
test ! -e build/pkgs
test ! -e build/herald-keys
openssl ecparam -name prime256v1 -genkey -noout -out test.key
openssl pkey -in test.key -pubout -out test.pub
HERALD_KEY=test.key bash "$script"
pkg="build/pkgs/desktop_${version}_x86_64.hpkg"
openssl dgst -sha256 -verify test.pub -signature "$pkg.sig" "$pkg"
check_db "$(sha256sum "$pkg" | cut -d' ' -f1)"
# A correctly signed meta-package must contain only the system manifest.
deps=()
while read -r component rest; do
    [[ -z "$component" || "$component" == \#* ]] || deps+=("$component")
done < tools/components.list
test "${#deps[@]}" -gt 0
tar -tf "$pkg" > members
printf 'manifest\n' | diff -u - members
tar -xOf "$pkg" manifest > manifest
diff -u - manifest <<EXPECTED
id=desktop
name=LoricaOS Desktop
version=$version
class=system
depends=${deps[*]}
EXPECTED

# Each package must match its own pin. Even a valid release must not
# silently replace an invalid local build or vice versa.
mkdir -p vendor/components
release=vendor/components/demo-1.hpkg
local_pkg=vendor/components/demo-1.local.hpkg
make_fixture() {
    printf '%s\n' "$1" > payload
    tar -cf "$2" payload
    sha256sum ./payload | sha256sum | cut -d' ' -f1
}
release_pin=$(make_fixture release "$release")
local_pin=$(make_fixture local "$local_pkg")
printf 'demo 1 %s %s\n' "$release_pin" "$local_pin" > tools/components.list
cp tools/components.list expected
bash tools/relock-components.sh
cmp expected tools/components.list
bash tools/fetch-components.sh
grep -qx local build/desktop-overlay/payload
printf 'demo\t1\t\t%s\n' "$(sha256sum "$local_pkg" | cut -d' ' -f1)" | cmp - "$db"
mv "$local_pkg" saved
bash tools/fetch-components.sh
grep -qx release build/desktop-overlay/payload
cp "$release" "$local_pkg"
if bash tools/fetch-components.sh >log 2>&1; then exit 1; fi
grep -q 'FINGERPRINT MISMATCH' log
test ! -s "$db"
echo 'desktop metadata: PASS'
