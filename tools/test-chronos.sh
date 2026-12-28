#!/bin/sh
set -eu
out="$(mktemp -d "${TMPDIR:-/tmp}/chronos.XXXXXX")"
trap 'rm -rf "$out"' EXIT HUP INT TERM
${CC:-cc} -UNDEBUG -O2 -Wall -Wextra -Werror tools/chronos-test.c -o "$out/test"
"$out/test"
