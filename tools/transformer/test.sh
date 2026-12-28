#!/bin/sh
# CI needs no downloaded weights. Pass a private GGUF path for the full test.
set -eu
if [ "$#" -gt 1 ]; then echo "usage: $0 [model.gguf]" >&2; exit 2; fi
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
if [ "$#" -eq 1 ]; then cp "$1" "$dir/model.gguf"; fi
cd "$(dirname "$0")/../.."
build() {
    name=$1
    shift
    "$cc" -std=c11 -O3 -Wall -Wextra -Werror ${CFLAGS:-} -pthread \
        -Iuser/lib/compute -Iuser/lib/transformer -Iuser/bin/story \
        "$@" -lm -o "$dir/$name"
}
cc=${CC:-cc}
build session tools/transformer/session_test.c user/lib/transformer/forward.c user/lib/compute/*.c
"$dir/session"
# Darwin marks the syscall declaration deprecated even when renamed for the mock.
for width in 8 64 512; do
    build gpu -DSTORY_AEGIS -Dsyscall=mock_projection -Wno-deprecated-declarations \
        -ULT_PREFILL_ROWS -DLT_PREFILL_ROWS="$width" tools/transformer/gpu_test.c user/bin/story/gpu.c \
        user/lib/transformer/forward.c user/lib/compute/*.c
    "$dir/gpu"
done
python3 -B tools/transformer/storylog_test.py
python3 -B tools/transformer/verify_context_test.py
python3 -B tools/transformer/verify_latency_test.py
[ "$#" -eq 1 ] || exit 0

for fixture in first second; do
    python3 tools/transformer/reference.py "$dir/model.gguf" --fixture "$fixture" \
        --logits "$dir/$fixture.f32" --text "$dir/$fixture.txt"
done
build parser tools/transformer/gguf_test.c user/lib/transformer/gguf.c user/lib/compute/*.c
"$dir/parser" "$dir/model.gguf"
if head -c 128 "$dir/model.gguf" | LC_ALL=C grep -aq qwen2; then
    sample=primes
    build tokenizer tools/transformer/qwen_tokenizer_test.c user/bin/story/model.c \
        user/lib/transformer/gguf.c user/lib/transformer/*tokenizer.c user/lib/compute/*.c
    python3 -B tools/transformer/qwen_reference_test.py "$dir/model.gguf"
else
    sample=bos
    build tokenizer tools/transformer/tokenizer_test.c user/lib/transformer/gguf.c \
        user/lib/transformer/*tokenizer.c user/lib/compute/*.c
fi
"$dir/tokenizer" "$dir/model.gguf"
build boot tools/transformer/boot.c user/bin/story/model.c user/bin/story/gpu.c user/lib/transformer/*.c user/lib/compute/*.c
"$dir/boot" "$dir"
build story user/bin/story/main.c user/bin/story/wire.c user/bin/story/model.c user/bin/story/gpu.c user/lib/transformer/*.c user/lib/compute/*.c
story() { "$dir/story" --model "$dir/model.gguf" "$@"; }
if [ "$sample" = primes ]; then
    build storyd user/bin/story/storyd.c user/bin/story/wire.c user/bin/story/model.c \
        user/bin/story/gpu.c user/lib/transformer/*.c user/lib/compute/*.c
    python3 -B tools/transformer/chat_test.py "$dir/storyd" "$dir/story" "$dir/model.gguf"
    story --chat --steps 8 'List the first five prime numbers.' > "$dir/first.out"
    story --chat --steps 8 'In one sentence, why does ice float on water?' > "$dir/second.out"
else
    test "$(story --threads 1 --steps 1)" = "Once"
    story --steps 8 > "$dir/first.out"
    story --steps 8 'The little girl' > "$dir/second.out"
fi
cmp "$dir/first.txt" "$dir/first.out"
cmp "$dir/second.txt" "$dir/second.out"
# A non-Aegis build must report the missing device without emitting a CPU token.
if output=$(story --gpu --steps 1 'test' 2>"$dir/gpu.err"); then exit 1; fi
test -z "$output"
grep -q '^story: generation failed (' "$dir/gpu.err"
if story --steps 8192 'The little girl' 2>/dev/null; then exit 1; fi
# Change one nonwinning logit. A check limited to the sampled token would miss this.
python3 - "$dir/first.f32" <<'PY'
import struct, sys
with open(sys.argv[1], 'r+b') as f:
    f.write(struct.pack('<f', -1000.0))
PY
if "$dir/boot" "$dir" >"$dir/negative.log" 2>&1; then exit 1; fi
grep -q "FAIL $sample step=0 index=0 " "$dir/negative.log"
echo "PASS CLI generation, context limit and rejected incorrect nonwinning logit"
