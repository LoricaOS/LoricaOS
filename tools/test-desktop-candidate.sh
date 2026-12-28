#!/usr/bin/env bash
# Exercise the real component loader against an offline, two-package fixture.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
lab=$(mktemp -d)
trap 'rm -rf "$lab"' EXIT
cd "$lab"
mkdir -p tools vendor/components local
cp "$here"/{build-env.sh,fetch-components.sh,desktop_packages.py,make-desktop-meta.sh} tools/
echo 1 > VERSION
echo 2 > GLYPH_VERSION
mkdir -p user/lib/glyph
echo fixture > user/lib/glyph/lumen_proto.h
wire=$(sha256sum user/lib/glyph/lumen_proto.h)
COMPONENTS_LIB=1 . tools/fetch-components.sh

pack() {
    local id=$1 arch=$2 version=$3 dest=$4 app=${1#lumen-}
    local stage; stage=$(mktemp -d "$lab/pkg.XXXXXX")
    mkdir -p "$stage/apps/$app" "$stage/etc/aegis/caps.d"
    printf 'id=%s\nname=Demo\narch=%s\nversion=%s\nclass=system\ndepends=lumen\n' \
        "$id" "$arch" "$version" > "$stage/manifest"
    printf 'glyph=2\nlumen_proto_sha256=%s\n' "${wire%% *}" >> "$stage/manifest"
    printf 'name=Demo\nexec=%s\n' "$app" > "$stage/apps/$app/app.ini"
    printf 'service\n' > "$stage/etc/aegis/caps.d/$app"
    # Nothing executes this fixture. Model the ELF header and Glyph path strings.
    printf '\177ELF\002\001%012d\076\000%044d' 0 0 > "$stage/apps/$app/$app"
    printf '/usr/share/fonts/%s\0' LoricaSans-Regular.ttf LoricaMono-Regular.ttf >> "$stage/apps/$app/$app"
    printf '%s %s\n' "$id" "$version" >> "$stage/apps/$app/$app"
    chmod 755 "$stage/apps/$app/$app"
    tar --format=ustar -cf "$dest" -C "$stage" manifest apps etc
}

reject() {
    if bash tools/fetch-components.sh --candidate "$1" > log 2>&1; then
        echo "Accepted invalid candidate: $2" >&2
        exit 1
    fi
    grep -Fq "$2" log || { cat log; exit 1; }
}

for id in lumen-editor lumen-terminal; do
    pkg="vendor/components/$id-1.hpkg"
    pack "$id" x86_64 1 "$pkg"
    printf '%s 1 %s\n' "$id" "$(compute_fingerprint "$pkg")" >> tools/components.list
done
bash tools/fetch-components.sh
cp build/desktop-overlay.db original.db
cp tools/components.list original.list
reject local 'No candidate packages'
pack extra x86_64 2 local/extra.hpkg
reject local 'Not a desktop component'
mv local/extra.hpkg local/lumen-terminal.hpkg
reject local 'invalid x86_64 manifest'
pack lumen-terminal arm64 2 local/lumen-terminal.hpkg
reject local 'invalid x86_64 manifest'
pack lumen-terminal x86_64 2 local/lumen-terminal.hpkg
bash tools/fetch-components.sh --candidate local
overlay=build/desktop-candidate/desktop-overlay
grep -aq 'lumen-terminal 2' "$overlay/apps/terminal/terminal"
grep -aq 'lumen-editor 1' "$overlay/apps/editor/editor"
grep -aq 'lumen-terminal 1' build/desktop-overlay/apps/terminal/terminal
grep -Fxq 'apps/terminal/terminal' "$overlay/etc/aegis/herald/owners/lumen-terminal.list"
sha=$(sha256sum local/lumen-terminal.hpkg | cut -d' ' -f1)
grep -Fxq "$(printf 'lumen-terminal\t2\t\t%s' "$sha")" "$overlay.db"
pack lumen-editor x86_64 3 vendor/components/lumen-editor-1.hpkg
reject local 'FINGERPRINT MISMATCH for lumen-editor'
grep -aq 'lumen-terminal 2' "$overlay/apps/terminal/terminal"
cmp original.db build/desktop-overlay.db
cmp original.list tools/components.list
for arch in arm64 x86_64; do
    bash tools/make-desktop-meta.sh --package "$arch" meta
    tar -xOf "meta/desktop_1_$arch.hpkg" manifest > manifest
    grep -Fxq "arch=$arch" manifest
    grep -Fxq 'depends=lumen-editor lumen-terminal' manifest
done
unset HERALD_KEY
(umask 077; bash tools/make-desktop-meta.sh)
cmp meta/desktop_1_x86_64.hpkg build/pkgs/desktop_1_x86_64.hpkg
test ! -e build/pkgs/desktop_1_x86_64.hpkg.sig
cp build/desktop-overlay.db original.db
cp meta/desktop_1_x86_64.hpkg local/
pack lumen-terminal x86_64 1 local/lumen-terminal.hpkg
# Rehearsal must not fill in missing inputs from the release cache.
if python3 tools/desktop_packages.py rehearse local > log 2>&1; then exit 1; fi
grep -q 'lumen-editor.hpkg' log
pack lumen-editor x86_64 1 local/lumen-editor.hpkg
python3 tools/desktop_packages.py rehearse local
grep -q '^desktop' build/desktop-rehearsal/desktop-overlay.db
cmp original.db build/desktop-overlay.db
cmp original.list tools/components.list
echo 'desktop candidate: PASS (isolated overlay, metadata, locked peers)'
