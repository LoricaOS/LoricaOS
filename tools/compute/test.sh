#!/bin/sh
# Build with the host C compiler. The library chooses ISA per process.
set -eu
cd "$(dirname "$0")/../.."
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cc=${CC:-cc}
flags="-std=c11 -O3 -Wall -Wextra -Werror -pthread"
"$cc" $flags ${CFLAGS:-} -Iuser/lib/compute -DLC_TEST_EMBEDDED \
    user/lib/compute/*.c user/bin/computetest/main.c \
    tools/compute/q4_test.c tools/compute/q8_test.c tools/compute/qk_test.c tools/compute/fp32_test.c -o "$dir/products"
"$dir/products"
"$cc" $flags ${CFLAGS:-} tools/compute/thread_test.c -o "$dir/threads"
"$dir/threads"
