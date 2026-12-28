#!/bin/sh
set -eu
out="$(mktemp -d "${TMPDIR:-/tmp}/boot-cmdline.XXXXXX")"
trap 'rm -rf "$out"' EXIT HUP INT TERM
${CC:-cc} -UNDEBUG -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations \
    tools/boot-cmdline-test.c -o "$out/test"
"$out/test"
