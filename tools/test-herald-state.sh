#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT INT TERM
mkdir "$TMP/root" "$TMP/dirs"
${CC:-cc} -std=c99 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Werror \
    -I"$ROOT/user/bin/herald" "$ROOT/tools/herald-dirs-test.c" \
    "$ROOT/user/bin/herald/tar.c" "$ROOT/user/bin/herald/db.c" \
    -o "$TMP/check-dirs"
(cd "$TMP/dirs" && "$TMP/check-dirs")

# Keep only the command helpers under test. No signing, network or admin code.
gc=-Wl,--gc-sections
if [ "$(uname -s)" = Darwin ]; then gc=-Wl,-dead_strip; fi
${CC:-cc} -std=c99 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -O1 -g -Wall -Wextra -Werror \
    -ffunction-sections "$gc" -I"$ROOT/user/lib/libinstall" -I"$ROOT/tools/herald-keys" \
    -I"$ROOT/user/bin/herald" "$ROOT/tools/herald-state-test.c" \
    "$ROOT/user/bin/herald/db.c" \
    "$ROOT/user/bin/herald/manifest.c" \
    -o "$TMP/check"
"$TMP/check" "$TMP/root"
