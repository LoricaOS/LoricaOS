# Qwen4 text inference on LoricaOS

This port links a static x86-64 musl executable using llama.cpp and GGML.
The two executables share the runner object, tokenizer, model loader, math
libraries and pthread backend. The only difference at link time is the
large-file adapter for Aegis. Use a CPU with AVX2, FMA, F16C and BMI2 and
expose those features to the guest. CUDA, OpenMP, external BLAS and the
CPU weight repacker are disabled.

## Build

Use an x86-64 Linux build host with CMake, Ninja, Git and a clean
[llama.cpp](https://github.com/ggml-org/llama.cpp) checkout. The port
pins revision `a5377922fc65d365f423e58a6999dbbfddbda2bd`. Run from the
LoricaOS source directory. The toolchain setup uses the project's Bootlin
musl GCC 15.1 package and can run entirely in a local build directory.

```sh
export CXX_TOOLCHAIN_PREFIX="$PWD/build/llama-cxx"
export CXX_TOOLCHAIN_CACHE="$PWD/build/llama-cxx-cache"
sh tools/setup-cxx-toolchain.sh
LLAMA_SRC=/path/to/llama.cpp JOBS=8 sh ports/llama/build.sh
```

The output defaults to `build/llama`. Set `BUILD` to select another
directory. Use a fresh directory when changing compilers or CMake options.
Model weights are supplied separately.

## Run the same workload

Install `build/llama/runner` with [the guest image builder](../../tools/qwen4/root-image.sh).
Without arguments it reads `/model.gguf` and runs the prompt below with
six greedy predictions, four threads and six rounds. The first run
includes cold access to tensor pages. Compare subsequent rounds separately.

For the Linux CPU reference use the matching `runner-linux` with the same GGUF.

```sh
build/llama/runner-linux "$MODEL" 'The capital of France is' 6 4 6
```

For a single prompt the CLI takes
`MODEL [PROMPT [STEPS [THREADS [ROUNDS [DRAFT [GPU [learned|neural|dflash2 PATH]]]]]]]`. Compare the
prompt and output IDs, layer count, model size and workload parameters
before comparing timings. The runner measures loading separately.
`first_ns` includes resetting the sequence and converting the first output
token to bytes. The first trial clears the full buffer. Later trials in
the same context reset the memory manager and the GPU recurrent mapping.
The pinned recurrent graph clears its initial row and the attention mask
excludes invalid entries. Each trial evaluates the entire prompt at
position zero. No generated prefix is carried over. Throughput after the first token is
`(STEPS - 1) × 1,000,000,000 / rest_ns` when there are at least two steps.
The benchmark uses a 512-position context, a maximum 64-token prompt and
a fixed number of predictions. Single prompts default to greedy CPU execution.

## Boot an isolated LoricaOS v2 test

Use the local Aegis build with the mmap gap reuse change. From the LoricaOS
tree, build the compute fixture and a kernel-only Limine ISO. The guest
mounts its ext2 root on an NVMe partition, which lets it fault in GGUF
pages from disk. The ordinary desktop and server images are unchanged.

```sh
export LOCAL_KERNEL=/absolute/path/to/aegis-stripped.elf
export LOCAL_KERNEL_SHA256="$(sha256sum "$LOCAL_KERNEL" | cut -d' ' -f1)"
make compute-iso
tools/qwen4/boot-iso.sh build/aegis-stripped.elf build/qwen4.iso
```

On an x86-64 Linux KVM host with e2fsprogs, util-linux, sgdisk, QEMU and
OVMF, use the runner and generated rootfs from the builds above. Set
`MODEL` to the single-file Qwen4-35B-A3B Q4_K_M GGUF. The tests use a
38 GiB guest and one new disk image per workload. Allow room for a second
copy of the image if the host filesystem cannot insert a range in place.
The scripts never attach a physical disk or a network device. The
benchmark service uses the standard service policy.

```sh
tools/qwen4/root-image.sh build/rootfs-compute.img build/llama/runner "$MODEL" build/qwen4.img
tools/qwen4/run-guest.sh build/qwen4.iso build/qwen4.img build/qwen4.serial
build/llama/runner-linux "$MODEL" >build/qwen4-linux.log
python3 tools/qwen4/verify_runner.py build/qwen4-linux.log build/qwen4.serial
```

Use `OVMF_DIR` to override the firmware folder. For the second workload,
a dash in the prompt position reads a single line from standard input.
The guest service supplies the same line from the image.

```sh
QWEN4_LONG=1 tools/qwen4/root-image.sh build/rootfs-compute.img build/llama/runner "$MODEL" build/planets.img
tools/qwen4/run-guest.sh build/qwen4.iso build/planets.img build/planets.serial
printf '%s\n' 'The planets of the solar system, in order from the Sun, are' |
    build/llama/runner-linux "$MODEL" - 64 4 6 >build/planets-linux.log
python3 tools/qwen4/verify_runner.py build/planets-linux.log build/planets.serial
python3 tools/qwen4/test_runner.py
```

The verifier pins the two measured workloads and their outputs to the
tested GGUF. Different model variants can generate different IDs. The
runner itself accepts other supported GGUF files. First use can take
seconds longer than a repeat, especially while faulting in experts from
the emulated disk. The current Aegis build reports an unsupported
sequential I/O hint during loading. The underlying mapping still works.

## Hybrid inference and speculative decoding

Build with `LORICA_Q4_GPU=1` to apply the GGML hooks in a private source
tree. This requires `patch` and produces `build/llama-gpu`. Use an Aegis
kernel built with `configs/nvidia_inference_defconfig`, the matching
[firmware bundle](../../docs/v2-nvidia-firmware.md) and a GB205 with both
graphics and audio functions already assigned to VFIO. Set
`QWEN4_VFIO_SLOT` to its PCI slot without a function suffix. QEMU needs
permission to pin 38 GiB of guest RAM.

### Run the paired suite

The suite runs the capital, planets and weekdays prompts. With a nonzero
draft window it compares each greedy run with a speculative run. This
example enables both GPU paths in the guest and the optional neural
drafter on both systems. Use the same GGUF, thread count, draft window
and drafting mode for the Linux CPU reference.

```sh
export LLAMA_SRC=/path/to/llama.cpp
LORICA_Q4_GPU=1 JOBS=8 sh ports/llama/build.sh
NVIDIA_FW=/path/to/nvidia.fw tools/qwen4/boot-iso.sh "$LOCAL_KERNEL" build/hybrid.iso
QWEN4_SUITE=1 QWEN4_GPU=3 QWEN4_ROUNDS=3 QWEN4_DRAFT=8 QWEN4_NEURAL=1 \
    tools/qwen4/root-image.sh build/rootfs-compute.img build/llama-gpu/runner \
    "$MODEL" build/hybrid.img
build/llama-gpu/runner-linux "$MODEL" suite 4 3 8 0 neural >build/reference.log
python3 tools/qwen4/spec-rollback.py build/llama-gpu/runner-linux "$MODEL"
QWEN4_VFIO_SLOT=0000:01:00 tools/qwen4/run-guest.sh \
    build/hybrid.iso build/hybrid.img build/hybrid.serial
python3 tools/qwen4/spec-check.py build/reference.log build/hybrid.serial
```

The suite CLI takes `MODEL suite [THREADS [ROUNDS [DRAFT [GPU [learned|neural|dflash2 PATH]]]]]`.
The guest defaults to four workers and four virtual CPUs. Set
`QWEN4_THREADS` when building the disk and `QWEN4_CPUS` when launching
the VM. For a GPU test the guest image builder grants `COMPUTE` to the
benchmark service. Keep the Linux reference at GPU mask 0.

| `QWEN4_GPU` | Guest execution |
| --- | --- |
| 0 | CPU only |
| 1 | Routed experts, vocabulary projection, wide Q8_0 attention weights and eligible DFlash2 projections |
| 2 | Single-token attention and gated delta updates |
| 3 | Both GPU paths |

### Drafting and rollback

Set `QWEN4_DRAFT=0` for greedy decoding or choose a maximum lookahead of
1 to 8 tokens. The suite defaults to 8. Prompt lookup proposes continuations
from matching suffixes in the current request. If equally long matches
disagree, it proposes only their shared prefix. Outside DFlash2 mode it also looks
for short, unambiguous phrases at a sentence opening or ending in a
capitalized name followed by punctuation. This path uses only confirmed
tokens and the current prompt. It recognizes a leading space on a repeated
word and abstains on split or non-ASCII words. These are lookup proposals
and undergo the same batch verification as all other guesses.

When lookup has no suggestion, the runner can ask a model for guesses.
Choose one mode in the disk builder and use the same mode after the GPU
mask on the Linux CLI. Each model requires a nonzero draft window.

| Guest image option | Final CLI argument | Draft source |
| --- | --- | --- |
| Leave all three options unset | Omit | Lookup alone |
| `QWEN4_NEURAL=1` | `neural` | Lookup followed by a neural network |
| `QWEN4_LEARNED=1` | `learned` | Lookup followed by a frequency table |
| `QWEN4_DFLASH=/absolute/path/to/draft.gguf` | `dflash2 PATH` | Lookup followed by a pretrained DFlash2 model |

The runner fits the neural and frequency models at startup using the
target tokenizer and short examples of prose, lists, settings and JSON in
[`runner.c`](../../tools/qwen4/runner.c). No second GGUF is required.
Each round starts with a fresh copy that learns only from the current
prompt and target-confirmed output. The runner reports startup training
separately as `fit_ns` and includes adaptation in `rest_ns`.

The neural mode first uses a [16-unit pointer network](../../tools/qwen4/spec-pointer.h)
to score earlier spans of the confirmed prefix. It can copy up to four
tokens, including names outside the trained vocabulary. Its training
passages are separate from the timed prompts.

If the pointer abstains, a second network trained for 20 epochs classifies the preceding
four tokens by features such as capitalization, digits and punctuation.
A 24-unit tanh layer and a softmax score up to 512 observed token IDs.
Each guess supplies the next token class until the window fills or the
top score falls below 85%. This cutoff gives no guarantee of target
agreement. The small corpus favors predictable formatting and offers
little coverage of general prose. The frequency table uses three
preceding token classes and an 80% threshold.

To check acceptance, match `[SPEC]` to the selected model's `[NEURAL]`,
`[LEARN]` or `[DFLASH]` rows by case and run. Subtract that model's
`proposed`, `accepted` and `rollbacks` from the corresponding `[SPEC]`
totals to get lookup's contribution. The `[POINTER]` counters are a
subset of `[NEURAL]`. Subtract them once to isolate the softmax network.
Rollbacks count batches with a rejected suffix. For each source with
proposals, its acceptance rate is `accepted / proposed`. To measure the
neural drafter's effect on speed, repeat the paired suite without
`QWEN4_NEURAL=1` and `neural`, keeping the same nonzero draft window.

The target verifies drafts in a batch. Both static runners retain the
single-token reduction order during verification. On x86-64 systems with
AVX-512VL and VNNI enabled, the [Q8 column kernel](q8-columns.h)
shares each Q8_0 weight block across two to nine input columns, preserving
independent 256-bit accumulators. Other shapes, data types and machines
fall back to GGML vector dots. This avoids a change in rounding from
`llamafile_sgemm` that can alter expert routing. During target verification
both runners also bypass GGML's tiled K-quant matrix operations. At eight
rows those operations can switch accumulation order before the SGEMM hook.
On the test GGUF that changed token 47 of the Planets response. Prompt
processing keeps its original reduction order. The masked DFlash2 decoder
uses the same Q8_0 column reductions on the guest and its CPU reference
when built with the GPU hooks.
A prebuilt shared llama library lacks these adjustments.
At the first mismatch the target emits its own correction and rolls back
the rejected suffix in both KV and recurrent state. The standalone
rollback test forces a correction in a numeric sequence and checks the
rest of the output against greedy decoding.

### Run with a DFlash2 companion

Start with the local Qwen4-35B-A3B Q4_K_M target GGUF and matching
single-file Basalt v2 Q4 pack. Set `MODEL` and `PACK` to those two paths.
The [extractor](../../tools/qwen4/dflash-extract.py) needs only Python 3.
It reads the pack's `dflash2` section and the target's tokenizer. The
tested pack stores its five draft layers in Q8_0 and BF16. The extractor
preserves the weight matrices and selector codebooks, widens BF16
normalization weights and convolution bases to FP32 and writes a new
GGUF. It refuses existing output paths.

By default the companion shares the target embeddings and output head.
Add `--tier` to embed the first sorted tier of `mtp/draft_vocab` as
absolute token IDs in `d2t`, plus the corresponding Q8_0 output rows.
The tested pack's first tier has 40,282 rows. llama.cpp maps these scores
back to the 248,320-token vocabulary before running the selector. The
target still verifies against the full vocabulary.

The following example uses the reduced head with the same firmware,
kernel, ISO and source checkout as the paired suite. Omit `--tier` to
test the shared head instead. Use fresh file names for each run.

```sh
python3 tools/qwen4/dflash-extract.py --tier "$PACK" "$MODEL" build/draft.gguf
BUILD="$PWD/build/dflash" LORICA_Q4_GPU=1 LORICA_Q4_DFLASH=1 JOBS=8 \
    sh ports/llama/build.sh
QWEN4_SUITE=1 QWEN4_GPU=3 QWEN4_ROUNDS=3 QWEN4_DRAFT=8 \
    QWEN4_DFLASH="$PWD/build/draft.gguf" tools/qwen4/root-image.sh \
    build/rootfs-compute.img build/dflash-gpu/runner "$MODEL" build/dflash.img
build/dflash-gpu/runner-linux "$MODEL" suite 4 3 8 0 dflash2 \
    build/draft.gguf >build/dflash-reference.log
QWEN4_VFIO_SLOT=0000:01:00 tools/qwen4/run-guest.sh \
    build/hybrid.iso build/dflash.img build/dflash.serial
python3 tools/qwen4/spec-check.py --pinned build/dflash-reference.log build/dflash.serial
```

The drafter reads the target's attention inputs at layers 20, 24, 28,
32 and 36. Each eight-position draft block starts with the last confirmed
token and seven mask tokens. The selector scores up to 16 candidates
per position. The lookahead can still reach eight through prompt lookup.
Only confirmed features enter the draft cache. Every new request resets
both contexts. Model loading is timed separately from drafting and
verification.

### What stays on the GPU

The GGUF stays memory-mapped. Aegis makes 4.5 GiB available for 8,192
replaceable Q4_K expert tiles of 576 KiB each. The runner divides the pool
evenly across 120 matrices, using 68 slots each (8,160 total). A 32-step
history favors recurring routes. For each matrix the coordinator can
upload one frequent miss for future steps.

For single-token decoding and batched draft verification, GGML can fuse
the gate and up projections, split SwiGLU and down projection when the
intermediate tensors have no other consumers. The runner enables the
multi-token expert path only on target batches requesting logits for
every position. Prompt evaluation keeps GGML's original reduction order
because small rounding differences can change the selected experts.

Aegis syscall 533 accepts up to nine packed Q8_K activations with up to
eight resident experts per token. The coordinator reads the router's
strided top-eight view, groups the routes with all three Q4_K matrices
resident and records which token feeds each one. The GPU
evaluates gate and up, applies SiLU to the gate, multiplies by up,
requantizes to Q8_K and projects down. Only the final FP32 expert rows
return to the CPU. While this runs, CPU workers compute every cold route
end to end using GGML's own dot products, SwiGLU and quantizer. Each
miss exposes sixteen gate/up tasks and sixteen down tasks. The last
worker to finish a half packs its activation block. Down tasks start
once both blocks are available for that expert.

When GGML must keep intermediate results, single-token decoding can still
use syscall 532 to batch up to 16 gate and up tiles sharing one input.
A separate down batch accepts up to eight tiles with one input per route.
Multi-token graphs that cannot fuse the complete chain use GGML.

By default the runner budgets 1,536 MiB for three groups of immutable
Q8_0 weights. Each full tile below has 960 rows of 2,048 weights and
occupies 2,088,960 bytes. The CPU handles partial tiles.

| Projection | Tile limit | Allocation |
| --- | ---: | --- |
| Target vocabulary | 258 | Full tiles from 248,320 rows |
| Wide target layers | 440 | 30 QKV/gate matrices of 12,288 rows and 10 query matrices of 8,192 rows |
| DFlash2 companion | 70 | 41 tiles for the 40,282-row head and 29 for feed-forward weights |

With `LORICA_Q4_EXTENDED=1`, the runner uses the 2,560 MiB Q8_0/BF16
pool in the matching Aegis inference kernel. It budgets 448 wide tiles
including the PLE key and up to 160 draft tiles. Another 200 full-sized
tiles cover 4,096- and 8,192-wide projections. The 256-wide projections
use up to 320 compact tiles of 261,120 bytes. BF16 weights use four
1 MiB tiles per matrix for up to 82 matrices. These are ceilings. The
actual resident set depends on which matrices the request uses.

The coordinator claims resident rows from the start of each matrix.
Other workers claim rows from the end, reusing each weight block across
the input columns. The driver launches up to 64 resident tiles per grid
for one column, including tiles scattered in VRAM. Target verification
reuses handles from single-token decoding. A wide projection must match
the registered weight address and the active two-to-nine-column target
window. Extended mode also reuses resident Q8_0 tiles for prompt batches
of up to 64 tokens. Expert chains can process prompts of two to seven
tokens when each expert receives fewer than eight rows. Larger groups
stay with GGML to preserve its reduction order. BF16 offload covers
single-token decoding and verification.

The [DFlash2 projection hook](../../tools/qwen4/dflash-gpu.h) runs only
in the masked decoder. Each eligible Q8_0 matrix can upload one new
tile with its first column and reuse that tile for later columns. A
shared target head uses the target's resident tiles. A reduced draft
head gets separate handles. Feature injection, the selector, convolution
and unsupported layouts stay with GGML. A short or failed submission
causes the CPU to recalculate every affected row in the unfinished
columns and stops further projection submissions.

Set these options when calling `ports/llama/build.sh` with
`LORICA_Q4_GPU=1`. Rebuild the guest image and use its matching Linux
reference. For the full verification path, use GPU mask 3 with
`LORICA_Q4_DFLASH=1 LORICA_Q4_BATCH_ATTN=1 LORICA_Q4_Q8_WINDOW=1`.
The two window options need the Aegis kernel with the extended
531 and 532 calls. Leave them unset with an older kernel.

To reproduce the extended RTX 5070 build, use a kernel with BF16
store and grouped projection support. It reserves 7,776 MiB of contiguous
VRAM. Set these options before the build command above.

```sh
export LORICA_Q4_GPU=1 LORICA_Q4_DFLASH=1 LORICA_Q4_EXTENDED=1
export LORICA_Q4_BATCH_ATTN=1 LORICA_Q4_Q8_WINDOW=1
export LORICA_Q4_COLD_VNNI=1 LORICA_Q4_SPARE_EXPERTS=1
```

Use `QWEN4_THREADS=11` when building the image, `QWEN4_CPUS=12`
when launching it, and `suite 11 3 8 0 dflash2` for the Linux
reference. Pass `--pinned --require-windows` to
`spec-check.py` to check the generated IDs and batched execution.
Leave `LORICA_Q4_EXTENDED` unset on the earlier inference kernel.

* `LORICA_Q4_WIDE_VERIFY=0` disables wide target verification on the GPU.
  Single-token projection and batched vocabulary work remain enabled.
* `LORICA_Q4_DRAFT_GPU=0` leaves masked DFlash2 projection on the CPU,
  preserving the same column packing and dot product order.
* `LORICA_Q4_Q8_WINDOW=1` batches two to nine Q8_0 columns in one
  grid. Each submission covers at most 64 tile-column pairs. A full
  12-tile layer with nine columns submits five columns then four.
* `LORICA_Q4_BATCH_ATTN=1` keeps recurrent state resident during draft
  verification and sends eligible causal queries in a single grid.
* `LORICA_Q4_PROFILE=1` records stage times and submission waits in ns.
  Omit it for an uninstrumented comparison.

The attention path checks both GPU programs against double precision
before timing. Each active gated delta layer uploads its 2 MiB recurrent
matrix when first seeded. Subsequent single-token updates alternate
between two VRAM buffers and return only the 16 KiB scores. The legacy
path flushes live matrices to GGML before multi-token verification.
In batch mode the kernel saves the state after the accepted prefix
and evaluates the next candidates tentatively. The following step
replays only the accepted rows. A new request discards the old state
without a final download.

The indexed attention graph stores one slice per token for windows
of two to eight, and pads nine tokens to two groups of eight. The
backend drops fully masked padding and reuses one shared KV prefix
when possible. For reordered tails, each query keeps its own reduction
order. Irregular masks and independent lists exceeding 1,024 total
KV rows stay on the CPU. Wide verification reuses resident tiles
seeded during single-token work. A cold request can do more CPU work
than the suite, which runs greedy decoding first.

### Check the results

`spec-check.py` compares token IDs, drafting activity and workload
settings between the Linux CPU reference and guest. It checks GPU work
against the kernel totals and requires successful guest shutdown. For the
tested Q4_K_M model, add `--pinned` to reject different outputs even when
both runs agree with each other. Omit it for other model variants.
Add `--require-windows` to the combined DFlash2 test with both logs to
reject a build that omitted an accelerated path, even when the CPU
fallback produced the right tokens.

* `[GPU-CHAIN]` counts syscall 533 calls and completed expert routes.
  Each route accounts for three projections. Each chain launches three
  grids total, independent of route count. Older recordings used four
  grids per route. The `pairs` counter measures paired gate and up batches through syscall 532.
* `[GPU-MULTI]` counts only the multi-token subset of `[GPU-CHAIN]`.
  `tokens` includes every position in each submitted batch. `routes`
  includes only the resident experts sent to the device. The driver
  reports matching counts under `Qwen4 verification`.
* `[GPU]` reports cache activity. Its `expert_hits` and the expert
  counters in `[GPU-BATCH]` cover syscall 532 only. They can be zero
  when all resident experts use syscall 533.
* `[Q8-PROJ]` counts the wide layer tiles within the dense totals.
* `[Q8-WINDOW]` records successful multi-column submissions across
  target and draft projections. Its tile-column counts are a subset
  of the dense counts. Compare with the kernel's `Qwen4 Q8 windows`.
* `[ATTN-WINDOW]` records recurrent calls, fresh tokens, replay rows,
  batched attention calls and actual queries, excluding padding.
* `[Q4-TIME]` partitions each trial's time after the first token.
  `[GPU-TIME]` measures coordinator wall time and time inside projection
  calls. `[PROFILE-ATTN]` times the attention and recurrent calls.
  The latter two cover the whole suite, including prefill, and can
  overlap other workers and the decode stages. Do not add these totals
  to each other or treat them as device execution times.
* `[Q8-WIDE]` counts the verification subset of `[Q8-PROJ]`. Each window
  refers to a single wide matrix. A tile served for two columns counts
  twice toward `tiles`.
* `[Q8-VERIFY]` counts vocabulary windows with GPU work, their total
  columns and the resident vocabulary tiles evaluated across them.
* `[Q8-DRAFT]` counts draft work within the dense totals. The sum of
  `heads` and `layers` equals `hits` plus `uploads`. The row appears
  only after the GPU processes a draft tile.
* In a profiling build, `[GPU-TIME]` reports worker zero's elapsed time
  per projection kind. `wall_ns` includes `dispatch_ns`, the time inside
  synchronous projection calls, including uploads and waiting. CPU workers
  may run concurrently and can finish after worker zero. Use these figures
  to compare coordinator costs. They exclude the implicit end-of-node
  barrier. `submissions` counts syscalls, while `tiles` counts requested
  dense tiles, routed experts for fused chains and individual tiles for
  other operations. The `_multi` kinds track target verification. The
  `draft` kind covers the eligible masked decoder projections.
* `[Q8-CPU]` reports CPU support and the count of verification groups that
  actually used the VNNI path. A nonzero feature flag alone shows support.
* `[ATTN]` and `[STATE]` track attention work and recurrent state transfers.

For a numerical diagnostic, build a separate runner that checks GPU
results against GGML on the CPU. Use the same suite commands with
`build/llama-check-gpu` in place of `build/llama-gpu` and fresh image and
log paths. The extra computation makes this build unsuitable for timing.

```sh
BUILD="$PWD/build/llama-check" LORICA_Q4_GPU=1 LORICA_Q4_CHECK=1 \
    sh ports/llama/build.sh
```

Inspect `[GPU-CHECK]` for the number of comparisons and maximum absolute
error per shape. A fused route checks its final output under `Q4_K_512`.
The gate and up results stay on the device, so a zero `Q4_K_2048` count
is expected if all projections use the fused path.

Run the draft prediction and verifier tests without a model or GPU.

```sh
mkdir -p build/llama
cc -std=c11 -O2 tools/qwen4/spec-test.c -lm -o build/llama/spec-test
build/llama/spec-test
cc -std=c11 -O2 tools/qwen4/dflash-selector-test.c -lm -o build/llama/dflash-selector-test
build/llama/dflash-selector-test
python3 tools/qwen4/dflash-extract-test.py
python3 tools/qwen4/spec-check-test.py
```

### Run the GGML mock tests

On an x86-64 Linux host, use Bash and the same pinned `LLAMA_SRC`
checkout. Build native shared GGML libraries in a separate directory.
These tests run without a GPU, VM or model file.

```bash
host="$PWD/build/ggml-host"
cmake -G Ninja -S "$LLAMA_SRC" -B "$host" \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
    -DCMAKE_LIBRARY_OUTPUT_DIRECTORY="$host/bin" \
    -DLLAMA_BUILD_COMMON=OFF -DLLAMA_BUILD_TOOLS=OFF -DLLAMA_BUILD_TESTS=OFF \
    -DLLAMA_BUILD_EXAMPLES=OFF -DLLAMA_BUILD_SERVER=OFF -DLLAMA_BUILD_APP=OFF \
    -DGGML_NATIVE=OFF -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON \
    -DGGML_AVX512=OFF -DGGML_CPU_REPACK=OFF -DGGML_OPENMP=OFF -DGGML_BLAS=OFF
cmake --build "$host" --target ggml-cpu --parallel 8
ggml="$LLAMA_SRC/ggml"
includes=(-Iports/llama -Itools/qwen4 -I"$ggml/include" -I"$ggml/src" -I"$ggml/src/ggml-cpu")
libs=(-L"$host/bin" -Wl,-rpath,"$host/bin" -lggml-cpu -lggml-base -pthread -lm)
cc -std=c11 -O2 -DLORICA_Q4_PROFILE -DLORICA_Q4_Q8_WINDOW "${includes[@]}" ports/llama/expert-test.c \
    "${libs[@]}" -o "$host/expert-test"
c++ -std=c++20 -O2 -DLORICA_Q4_BATCH_ATTN "${includes[@]}" ports/llama/attn-test.cpp \
    "${libs[@]}" -o "$host/attn-test"
cc -std=c11 -O2 "${includes[@]}" tools/qwen4/q8-columns-test.c \
    "${libs[@]}" -o "$host/q8-columns-test"
"$host/expert-test"
"$host/attn-test"
"$host/q8-columns-test"
```

The expert test builds a GGML graph and checks the paired and fully
fused paths against the separate CPU operations. It also covers scattered
routes, padded router views, fully resident 72-route submissions,
mixed CPU/GPU batches, cache replacement, a 64-tile vocabulary batch
and partial failures. It compares every row for 8,192- and 12,288-row
layers, including mixed CPU/GPU windows, a poisoned third column and
CPU recovery. The [draft tests](../../tools/qwen4/dflash-gpu-test.h)
exercise the companion's independent output head and weight cache.
The profiling build checks the wide submission and column counts.
The attention test covers input packing, worker coordination, recurrent
state handoff and failure recovery. The Q8 test checks that 11 workers
cover padded rows in 2–9 columns and that outputs match AVX2 bit for
bit on VNNI hardware. Use the paired suite above to check
the actual GPU programs and transfers.

## Large model mappings

Aegis limits individual mappings to 4 GiB. The guest requests adjacent
read-only mappings in increasing order, using 1 GiB chunks and a final
chunk of up to 2 GiB. If two chunks are separated, the adapter unmaps
what it acquired and fails the load. Linux commonly returns decreasing
addresses, so running the guest executable there can report a mapping
error even when there is ample RAM. The Linux executable uses the native
single mapping.

Run the adapter's host test from the repository root.

```sh
mkdir -p build/llama
cc -std=c11 -D_GNU_SOURCE ports/llama/large-map.c ports/llama/large-map-test.c \
    -o build/llama/large-map-test
build/llama/large-map-test
```
