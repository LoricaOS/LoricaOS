#!/bin/sh
set -eu
out="$(mktemp -d "${TMPDIR:-/tmp}/vigil-power.XXXXXX")"
trap 'rm -rf "$out"' EXIT HUP INT TERM
${CC:-cc} -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations \
    -DENOCAP=EPERM tools/vigil-power-test.c -o "$out/test"
(cd "$out" && ./test)
