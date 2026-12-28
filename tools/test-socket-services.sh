#!/bin/sh
set -eu
out="$(mktemp -d "${TMPDIR:-/tmp}/socket-services.XXXXXX")"
trap 'rm -rf "$out"' EXIT HUP INT TERM
for test in socket-services tcp-probes; do
    ${CC:-cc} -UNDEBUG -O2 -Wall -Wextra -Werror "tools/$test-test.c" -o "$out/$test"
    "$out/$test"
done
