#!/bin/sh
set -eu
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${HOST_CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -O2 \
    "$here/test-frame.c" "$here/frame.c" -o "$tmp/test-frame"
(cd "$tmp" && ./test-frame)
"${HOST_CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -O2 \
    "$here/test-stream.c" "$here/frame.c" -o "$tmp/test-stream"
(cd "$tmp" && ./test-stream)
