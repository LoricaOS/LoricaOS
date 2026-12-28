#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ggml_compute_params;
struct ggml_tensor;

// Enable before starting GGML workers. Each hook is called collectively
// and returns false on every worker when GGML should execute the node.
int lorica_attn_init(void);
void lorica_attn_stats(void);

// A single runner owns the model's recurrent state. Bracket every
// decode step. With LORICA_Q4_BATCH_ATTN, bracket draft windows too.
// Otherwise flush before a draft to return recurrent state to GGML.
// Reset discards the current request without a final download.
int lorica_attn_reset(void);
int lorica_attn_begin(void);
int lorica_attn_end(void);
int lorica_attn_flush(void);
bool lorica_q4_gdn(const struct ggml_compute_params *, struct ggml_tensor *);
bool lorica_q4_attn(const struct ggml_compute_params *, struct ggml_tensor *);
bool lorica_q4_state_copy(const struct ggml_compute_params *, const struct ggml_tensor *);

#ifdef __cplusplus
}
#endif
