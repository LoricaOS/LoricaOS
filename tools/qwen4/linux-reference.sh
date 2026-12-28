#!/bin/sh
# Linux comparison for the CPU-only LoricaOS runner.
# Set RUNNER to build/llama/runner-linux for the matched static AVX2 build.
# Otherwise use the installed CPU-only llama.cpp shared libraries.
set -eu
if [ "$#" -eq 0 ]; then
    echo "usage: $0 MODEL [PROMPT [STEPS [THREADS [ROUNDS]]]]" >&2
    exit 2
fi
if [ -n "${RUNNER:-}" ]; then
    exec "$RUNNER" "$@"
fi
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
src=${LLAMA_SRC:?"set LLAMA_SRC to the built llama.cpp checkout"}
lib=${LLAMA_LIB:-"$src/build/bin"}
rev=a5377922fc65d365f423e58a6999dbbfddbda2bd
test "$(git -C "$src" rev-parse HEAD)" = "$rev" || {
    echo "expected llama.cpp revision $rev" >&2
    exit 1
}
work=$(mktemp -d)
trap 'rm -f -- "$work/runner"; rmdir -- "$work"' EXIT
"${CC:-cc}" -std=c11 -O3 -Wall -Wextra -Werror \
    -I"$src/include" -I"$src/ggml/include" "$here/runner.c" \
    -L"$lib" -Wl,-rpath,"$lib" -lllama -lggml -lggml-base -lm -o "$work/runner"
OMP_DYNAMIC=FALSE OMP_NUM_THREADS="${4:-4}" "$work/runner" "$@"
