#!/bin/sh
set -eu

out=$(mktemp -d "${TMPDIR:-/tmp}/vigil-diagnostics.XXXXXX")
trap 'rm -rf "$out"' EXIT HUP INT TERM
cc -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations \
    tools/vigil-diagnostics-test.c -o "$out/test"
(cd "$out" && ./test)
