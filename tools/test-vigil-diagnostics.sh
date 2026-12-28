#!/bin/sh
set -eu

out="$(mktemp -d "${TMPDIR:-/tmp}/vigil-diagnostics.XXXXXX")"
trap 'rm -rf "$out"' EXIT HUP INT TERM
for test in diagnostics power; do
    ${CC:-cc} -UNDEBUG -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations \
        "tools/vigil-$test-test.c" -o "$out/$test"
    (cd "$out" && "./$test")
done
