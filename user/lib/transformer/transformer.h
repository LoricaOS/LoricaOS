#ifndef LORICA_TRANSFORMER_H
#define LORICA_TRANSFORMER_H

#include "compute.h"
#include <stdint.h>

/* Llama and Qwen2 GGUF v3 models. Token strings and weight views borrow the file
 * bytes. Keep that storage alive and immutable for the model's lifetime.
 * LT_CONTEXT bounds prompt storage. Each model sets its own context limit. */
enum {
    LT_MAX_DIM = 1536, LT_MAX_FF = 8960, LT_MAX_LAYERS = 28,
    LT_CONTEXT = 8192, LT_VOCAB = 32000, LT_MAX_VOCAB = 151936,
    LT_MAX_MERGES = 160000
};
enum { LT_LLAMA, LT_QWEN2 };

/* Syscall 529 accepts up to 512 rows. Use -DLT_PREFILL_ROWS=64 or 8
 * when building against earlier versions of the GPU driver. */
#ifndef LT_PREFILL_ROWS
#define LT_PREFILL_ROWS 512
#endif
#if LT_PREFILL_ROWS != 8 && LT_PREFILL_ROWS != 64 && LT_PREFILL_ROWS != 512
#error "LT_PREFILL_ROWS must be 8, 64 or 512"
#endif

typedef struct {
    const char *data;
    uint32_t len;
    float score;
    int32_t type;
} lt_piece;

typedef struct {
    const char *data;
    uint32_t len;
} lt_merge;

typedef struct {
    const uint8_t *data;
    uint32_t type; /* GGML quantization ID, independent for each tensor */
} lt_matrix;

typedef struct {
    lt_matrix q, k, v, o, gate, up, down;
    const float *attn_norm, *ffn_norm;
    const float *q_bias, *k_bias, *v_bias;
} lt_layer;

typedef struct {
    lt_matrix embedding, output;
    const float *output_norm;
    float eps, rope_base;
    uint32_t arch, vocab, bos, eos, n_merges;
    uint32_t dim, ff, heads, kv_heads, head_dim, n_layers, context;
    lt_layer layers[LT_MAX_LAYERS];
    lt_piece pieces[LT_MAX_VOCAB];
    lt_merge merges[LT_MAX_MERGES];
} lt_model;

typedef struct lt_session lt_session;

/* Return zero or a positive errno. Allocate the large model view on the heap.
 * The file base must be aligned for float. One submitter per session and pool. */
int lt_parse(lt_model *model, const void *data, size_t length);
int lt_session_create(lt_session **out, const lt_model *model, lc_pool *pool);
void lt_session_destroy(lt_session *s);
size_t lt_position(const lt_session *s);

/* Optional synchronous matrix-vector backend. For each projection compute
 * out[rows] = W[rows,cols] * x[cols]. Return ENOTSUP to leave that matrix
 * on the CPU. Any other error stops the step before advancing the cache.
 * The caller owns opaque and may detach the callback by passing NULL. */
typedef int lt_project_fn(void *opaque, uint32_t type, const void *weights,
                          const float *x, float *out, size_t rows, size_t cols);
int lt_session_set_projector(lt_session *s, lt_project_fn *fn, void *opaque);

/* A whole-token backend owns the sequence's KV cache. Attach it only before
 * the first token. It consumes dim embedding floats and head_dim interleaved
 * cosine/sine values and fills model->vocab logits. Any error stops generation
 * without falling back to the individual projections or advancing position. */
typedef int lt_forward_fn(void *opaque, const float *embedding, const float *rotation,
                          float *logits, size_t position);
int lt_session_set_forward(lt_session *s, lt_forward_fn *fn, void *opaque);

/* Optional batched prefix callback. The two row-major arrays have strides
 * dim and head_dim. A batch commits all rows or none and produces no scores.
 * A forward-only backend consumes prefixes via its original token callback. */
typedef int lt_prefill_fn(void *opaque, const float *embeddings, const float *rotations,
                          size_t rows, size_t position);
/* Optional greedy decision on the device. Return the lowest token ID
 * attaining the maximum and reject non-finite scores as for full logits. */
typedef int lt_select_fn(void *opaque, const float *embedding, const float *rotation,
                         uint32_t *winner, size_t position);
int lt_session_set_decoder(lt_session *s, lt_forward_fn *forward,
                           lt_prefill_fn *prefill, lt_select_fn *select, void *opaque);

/* Append every token in the supplied prefix. Pass the final prompt token
 * separately to lt_step to obtain predictions. Invalid IDs and insufficient
 * space consume nothing. After a backend error lt_position reports how many
 * tokens the session has committed, including earlier successful batches. */
int lt_prefill(lt_session *s, const uint32_t *tokens, size_t count);

/* Consume one token, append to the KV cache, and return model->vocab logits and
 * their greedy winner. A decoder with a selection callback accepts NULL logits
 * to return just the winner. Feed the winner back to generate another token. */
int lt_step(lt_session *s, uint32_t token, float *logits, uint32_t *next);

/* Llama encoding includes BOS. Decoding writes raw bytes without a terminator.
 * Set first on the first piece after BOS to strip Llama's initial space. */
int lt_encode(const lt_model *model, const char *prompt,
              uint32_t tokens[LT_CONTEXT], size_t *count);
int lt_encode_chat(const lt_model *model, const char *prompt,
                   uint32_t tokens[LT_CONTEXT], size_t *count);
/* Append a Qwen turn after consuming IM_END from the previous assistant. */
int lt_encode_followup(const lt_model *model, const char *prompt,
                       uint32_t tokens[LT_CONTEXT], size_t *count);
int lt_decode(const lt_model *model, uint32_t token, int first,
              char *out, size_t capacity, size_t *written);

#endif
