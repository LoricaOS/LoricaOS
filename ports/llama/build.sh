#!/bin/sh
# Run on an x86-64 Linux build host after tools/setup-cxx-toolchain.sh.
# Install build/llama/runner in LoricaOS. For the same workload on Linux:
#   build/llama/runner-linux MODEL.gguf 'The capital of France is' 6 4 6
set -eu
src=${LLAMA_SRC:?"set LLAMA_SRC to an unmodified llama.cpp checkout"}
rev=a5377922fc65d365f423e58a6999dbbfddbda2bd
test "$(git -C "$src" rev-parse HEAD)" = "$rev" || {
    echo "expected llama.cpp revision $rev" >&2
    exit 1
}
git -C "$src" diff --quiet HEAD -- || { echo "dirty llama.cpp checkout" >&2; exit 1; }

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
out=${BUILD:-"$here/../../build/llama"}
prefix=${CXX_TOOLCHAIN_PREFIX:-/opt/aegis-cxx}/bin/x86_64-buildroot-linux-musl-
cc=${prefix}gcc
cxx=${prefix}g++
flags="-fno-pie -ffunction-sections -fdata-sections"
options=
# Stage the pinned sources in an isolated GPU build tree. The caller's
# checkout and the default CPU-only build are left untouched.
if [ "${LORICA_Q4_GPU:-0}" = 1 ]; then
    out="$out-gpu"
    mkdir -p "$out/source"
    if [ ! -f "$out/.staged-$rev" ] || ! cmp -s "$here/ggml-gpu.patch" "$out/.staged-$rev"; then
        git -C "$src" archive -o "$out/src.tar" "$rev"
        tar -xf "$out/src.tar" -C "$out/source"
        patch -d "$out/source" -p1 -F0 < "$here/ggml-gpu.patch"
        cp "$here/ggml-gpu.patch" "$out/.staged-$rev"
    fi
    src="$out/source"
    for f in expert.c expert.h q8-columns.h attn.cpp attn.h; do
        dest="$src/ggml/src/ggml-cpu/$f"
        cmp -s "$here/$f" "$dest" || cp "$here/$f" "$dest"
    done
    draft="$here/../../tools/qwen4/dflash-gpu.h"
    dest="$src/ggml/src/ggml-cpu/dflash-gpu.h"
    cmp -s "$draft" "$dest" || cp "$draft" "$dest"
    flags="$flags -DLORICA_Q4_GPU"
    # Keep optional instrumentation local to the coordinator and the two
    # backend hooks so changing the measurements does not rebuild llama.
    if [ "${LORICA_Q4_CHECK:-0}" = 1 ]; then
        options="$options LORICA_Q4_CHECK"
    fi
    if [ "${LORICA_Q4_COLD_VNNI:-0}" = 1 ]; then
        options="$options LORICA_Q4_COLD_VNNI"
    fi
    if [ "${LORICA_Q4_SPARE_EXPERTS:-0}" = 1 ]; then
        options="$options LORICA_Q4_SPARE_EXPERTS"
    fi
    if [ "${LORICA_Q4_Q8_WINDOW:-0}" = 1 ]; then
        options="$options LORICA_Q4_Q8_WINDOW"
    fi
    if [ "${LORICA_Q4_EXTENDED:-0}" = 1 ]; then
        options="$options LORICA_Q4_EXTENDED"
    fi
    if [ "${LORICA_Q4_BATCH_ATTN:-0}" = 1 ]; then
        options="$options LORICA_Q4_BATCH_ATTN"
    fi
    if [ "${LORICA_Q4_DRAFT_GPU:-1}" = 0 ]; then
        options="$options LORICA_Q4_DRAFT_GPU=0"
    fi
    if [ "${LORICA_Q4_WIDE_VERIFY:-1}" = 0 ]; then
        options="$options LORICA_Q4_WIDE_VERIFY=0"
    fi
fi
if [ "${LORICA_Q4_PROFILE:-0}" = 1 ]; then
    options="$options LORICA_Q4_PROFILE"
fi
cmake -G Ninja -S "$src" -B "$out" \
    -DLORICA_Q4_OPTIONS="$(printf %s "${options# }" | tr ' ' ';')" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER="$cc" -DCMAKE_CXX_COMPILER="$cxx" \
    -DCMAKE_C_FLAGS="$flags" -DCMAKE_CXX_FLAGS="$flags" \
    -DCMAKE_EXE_LINKER_FLAGS="-static -no-pie" \
    -DBUILD_SHARED_LIBS=OFF -DLLAMA_BUILD_COMMON=OFF -DLLAMA_BUILD_TESTS=OFF \
    -DLLAMA_BUILD_TOOLS=OFF -DLLAMA_BUILD_EXAMPLES=OFF -DLLAMA_BUILD_SERVER=OFF \
    -DLLAMA_BUILD_APP=OFF -DLLAMA_OPENSSL=OFF -DGGML_BACKEND_DL=OFF \
    -DGGML_STATIC=ON -DGGML_LLAMAFILE=ON -DGGML_OPENMP=OFF -DGGML_BLAS=OFF -DGGML_CCACHE=OFF \
    -DGGML_NATIVE=OFF -DGGML_CPU_REPACK=OFF -DGGML_CUDA=OFF \
    -DGGML_SSE42=ON -DGGML_AVX=ON -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON \
    -DGGML_BMI2=ON -DGGML_AVX512=OFF
cmake --build "$out" --target llama --parallel "${JOBS:-4}"

for option in $options; do flags="$flags -D$option"; done

# Both reference runs share all compute objects. Only the guest needs
# to adapt calls exceeding the single-mapping limit in Aegis.
runner=${RUNNER_SRC:-"$here/../../tools/qwen4/runner.c"}
if [ "${LORICA_Q4_DFLASH:-0}" = 1 ]; then
    flags="$flags -DLORICA_Q4_DFLASH=1"
    "$cxx" -std=c++20 -O2 $flags -I"$src/src" -I"$src/include" -I"$src/ggml/include" \
        -c "$here/../../tools/qwen4/dflash-tap.cpp" -o "$out/dflash-tap.o"
fi
"$cc" -std=c11 -O3 $flags -Wall -Wextra -DLORICA_Q4_SGEMM_WRAP -I"$src/ggml/src" -I"$src/ggml/src/ggml-cpu" -I"$here" -I"$src/include" -I"$src/ggml/include" \
    -c "$runner" -o "$out/runner.o"
link_runner() {
    name=$1
    shift
    if [ "${LORICA_Q4_DFLASH:-0}" = 1 ]; then
        set -- "$out/dflash-tap.o" "$@"
    fi
    "$cxx" -static -no-pie -Wl,--gc-sections,--wrap=llamafile_sgemm \
        -Wl,--wrap=ggml_compute_forward_mul_mat_tiled,--wrap=ggml_compute_forward_mul_mat_id_tiled -s -o "$out/$name" \
        "$out/runner.o" "$@" -L"$out/src" -L"$out/ggml/src" \
        -lllama -lggml -lggml-cpu -lggml-base -lm -pthread
}
link_runner runner-linux
"$cc" -std=c11 -O3 $flags -Wall -Wextra -D_GNU_SOURCE -c "$here/large-map.c" -o "$out/large-map.o"
link_runner runner "$out/large-map.o" -Wl,--wrap=mmap,--wrap=mmap64,--wrap=munmap
