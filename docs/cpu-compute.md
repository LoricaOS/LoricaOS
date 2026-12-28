# CPU matrix multiplication

LoricaOS programs can link a small synchronous CPU library. Build it with
`make user/lib/compute/libcompute.a`, include `user/lib/compute` in the
compiler's header search path, and put `user/lib/compute/libcompute.a -lpthread`
after the application objects on the link line. The baseline build must run on
every supported CPU. Each SIMD kernel selects its own instruction set.

```c
#include "compute.h"

int example(const float *a, const float *b, const void *w, float *c, float *q)
{
    lc_pool *pool;
    int err = lc_pool_create(&pool, 4, LC_AUTO);
    if (err)
        return err;
    err = lc_gemm(pool, a, b, c, 128, 512, 512);
    if (!err)
        err = lc_gemm_q4(pool, a, w, q, 128, 512, 512);
    lc_pool_destroy(pool);
    return err;
}
```

Reuse the pool across layers. Its thread count includes the caller. Three
workers stay alive between calls in this example. Workers divide output rows
for batches and can divide columns for single-token projections. Give each
pool one submitting thread and destroy it after the final call returns.

## Buffer layout

All dimensions are positive, in argument order M, N, K. Use contiguous
row-major arrays. A holds M × K floats. Each output holds M × N floats
and must be disjoint from its inputs.

`lc_gemm` multiplies A by B, a K × N array of floats. All quantized calls
multiply A by the transpose of W. W has N contiguous packed rows of K
weights, one row per output column. Packed bytes can start at any address.
Float arrays need the usual alignment for `float`.

All paths accumulate in FP32. Fused operations and reduction order can change
rounding across backends. The caller owns the buffers and supplies their full
storage. Status functions return zero on success or a positive errno value.
Invalid arguments and overlapping outputs return `EINVAL`. Matrix size
checks can return `EOVERFLOW`. A forced unsupported backend returns `ENOTSUP`.

## Quantized tensors

Read the type ID from each GGUF tensor descriptor. For example, the
[Stories42M and Stories110M models](transformer.md) use a mix of formats
under the file label `Q4_K_M`. Both use Q4_K for token embeddings and Q6_K
for the final vocabulary projection. The 1,376-wide Stories42M feed-forward
down projections use Q5_0 and Q8_0.

| C constant | GGML ID | Weights per block | Bytes per block |
|---|---:|---:|---:|
| `LC_Q4_0` | 2 | 32 | 18 |
| `LC_Q5_0` | 6 | 32 | 22 |
| `LC_Q8_0` | 8 | 32 | 34 |
| `LC_Q4_K` | 12 | 256 | 144 |
| `LC_Q6_K` | 14 | 256 | 210 |

The generic calls in [compute.h](../user/lib/compute/compute.h) require K to
be a multiple of the block width.

- `lc_row_bytes(type, k)` returns one packed row's length in bytes. A zero
  result means the type or width is invalid. Check the available file span
  before indexing or submitting rows.
- `lc_dequantize(type, row, out, k)` expands one row into K floats. It needs
  no pool and requires separate input and output buffers.
- `lc_gemm_quant(pool, type, a, w, c, m, n, k)` consumes N packed rows
  directly. Workers expand at most one block at a time for Q5_0, Q4_K and
  Q6_K, reusing that block across the batch.

This example projects one 512-channel activation against a Q6_K tensor.
Each row uses 420 bytes. Dividing the supplied length by the row stride
avoids overflowing the product of the row count and stride.

```c
#include "compute.h"
#include <errno.h>

int project(lc_pool *pool, const float *input, const void *weights,
            size_t bytes, size_t rows, float *output)
{
    size_t stride = lc_row_bytes(LC_Q6_K, 512);
    if (!stride || rows > bytes / stride)
        return EINVAL;
    return lc_gemm_quant(pool, LC_Q6_K, input, weights, output, 1, rows, 512);
}
```

The dedicated `lc_gemm_q4` and `lc_gemm_q8` calls also accept a partial last
block. Store a full final block in every row. The row sizes are
`18 * ceil(K / 32)` and `34 * ceil(K / 32)` respectively. The kernels ignore
unused weights and read exactly K activations per row.

### Block layout

Binary16 scales use little-endian storage. The row decoder in
[qk.c](../user/lib/compute/qk.c) implements the following layouts.

- **Q4_0** stores a scale and 16 bytes of paired nibbles. The low nibbles hold
  positions 0–15 and the high nibbles hold positions 16–31. Multiply each
  nibble minus eight by the scale.
- **Q5_0** adds a 32-bit high-bit mask between the scale and paired nibbles.
  Bit i supplies the fifth bit of weight i. Subtract 16 before scaling.
- **Q8_0** stores a scale followed by 32 signed bytes.
- **Q4_K** stores two scales, 12 bytes of packed six-bit scales and minima,
  then 128 bytes of nibbles. Each group of 32 weights has one scale and one
  minimum. A weight is `d * group_scale * nibble - dmin * group_min`.
- **Q6_K** stores 128 bytes of low nibbles, 64 bytes of high two-bit fields,
  16 signed group scales and one binary16 scale. Each group covers 16 weights.
  A weight is `d * group_scale * (six_bit_value - 32)`.

## Dispatch and OS support

`lc_pool_backend(pool)` reports the selected backend. `LC_AUTO` checks CPUID
and the enabled register state from XGETBV. `LC_AVX2` requires AVX2, FMA,
F16C and OS support for YMM. `LC_AVX512` also requires AVX-512F, AVX-512BW
and OS support for opmask and ZMM registers. The baseline is `LC_SCALAR`.
On x86-64, look for `[CPU] XSTATE AVX-512 mask=0xe7` in the Aegis boot log.
Old kernel builds may only enable YMM. For programs using alternate signal
stacks, allow room for the 3,248-byte extended signal frame, alignment and
handler stack use. A 2 KiB alternate stack is insufficient.

## Verification

Run the host suite without any model files. The optional sanitizer runs
require a compiler and runtime that support the selected sanitizer.

```sh
sh tools/compute/test.sh
CFLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" sh tools/compute/test.sh
CFLAGS="-fsanitize=thread" sh tools/compute/test.sh
```

For every available backend, [qk_test.c](../tools/compute/qk_test.c)
generates weights and exact expected results before packing them. It checks
decoded rows and 90 products across five types, three K widths per type,
three batch sizes and one- and four-thread pools. It also rejects invalid
widths and types, overlapping buffers and oversized products. Other tests
exercise 1,445 tail cases each for Q4_0 and Q8_0, 144 FP32 guard-page cases,
worker reuse, uneven work splits and recovery from worker creation failures.

For a native guest, use a kernel built from a matching Aegis tree. The
following example uses KVM on a host that exposes AVX-512 to the guest.

```sh
kernel=/absolute/path/to/Aegis/build/aegis-stripped.elf
make compute-iso LOCAL_KERNEL="$kernel" LOCAL_KERNEL_SHA256="$(sha256sum "$kernel" | cut -d' ' -f1)"
qemu-system-x86_64 -machine q35,accel=kvm -cpu host -smp 4 -m 2048 \
  -nic none -device virtio-rng-pci -display none -monitor stdio -no-reboot \
  -vga std -global VGA.xres=800 -global VGA.yres=600 \
  -serial file:compute.serial -cdrom build/loricaos-compute.iso -boot order=d
```

Once `[COMPUTE] PASS` and the login prompt appear in the serial log, enter
`system_powerdown` in the QEMU monitor. Verify the records and halt.

```sh
python3 tools/compute/verify.py compute.serial --expect avx512
grep -F '[AEGIS] System halted.' compute.serial
```

Use `--expect avx2` or `--expect scalar` on narrower guests. The verifier
checks the login prompt, each backend, worker counts, output hashes and
the ordered test records, including `quant backend=avx512 products=90`
on an AVX-512 guest.

Normal OS images omit the test executable, policy and service. The compute
image uses synthetic inputs by default. Run `/bin/computetest --bench` to
measure warm FP32 and Q4_0 calls. To time the boot run, rebuild the test
executable with `-DLC_BENCH_DEFAULT` in its CPPFLAGS and pass `--bench` to
the verifier.
For an optional real-weight check, generate a private fixture header using
`python3 /path/to/Aegis/tools/nvidia-weights.py /path/to/stories15M-q4_0.gguf /tmp/fixture.h`.
Rebuild the test executable with `-DLC_MODEL_TEST -include /tmp/fixture.h` and
pass `--weights` to the verifier. Regenerate the test image after changing
build flags. Keep model data and generated headers outside the source tree.
