#!/bin/sh
set -eu
out="$(mktemp -d "${TMPDIR:-/tmp}/vigil-launch.XXXXXX")"
trap 'rm -rf "$out"' EXIT HUP INT TERM
${CC:-cc} -UNDEBUG -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations \
    -DENOCAP=EPERM tools/vigil-launch-test.c -o "$out/test"
"$out/test"
${CC:-cc} -UNDEBUG -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations \
    tools/vigil-services-test.c -o "$out/services-test"
(cd "$out" && ./services-test)
${CC:-cc} -UNDEBUG -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations \
    tools/vigil-first-boot-test.c -o "$out/first-boot"
mkdir "$out/fixture"
(cd "$out/fixture" && ../first-boot)
