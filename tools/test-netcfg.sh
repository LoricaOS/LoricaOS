#!/bin/sh
set -eu
out="$(mktemp -d "${TMPDIR:-/tmp}/netcfg.XXXXXX")"
trap 'rm -rf "$out"' EXIT HUP INT TERM
${CC:-cc} -UNDEBUG -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations \
    tools/netcfg-test.c -o "$out/test"
"$out/test"
