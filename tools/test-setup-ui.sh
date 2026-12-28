#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Omit the uncalled app entry points and their guest-only dependencies.
case $(uname) in
    Darwin) strip=-Wl,-dead_strip ;;
    *) strip=-Wl,--gc-sections ;;
esac
g=user/lib/glyph
${HOST_CC:-cc} -O1 -Wall -Wextra -Wno-deprecated-declarations -ffunction-sections -fdata-sections "$strip" \
    -I"$g" -Iuser/lib/libinstall tools/setup-ui-test.c user/lib/libinstall/run.c \
    "$g"/controls.c "$g"/layout.c "$g"/draw.c "$g"/font.c "$g"/theme.c -lm -o "$tmp/views"
"$tmp/views"
