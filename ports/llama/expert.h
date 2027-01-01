#ifndef LORICA_EXPERT_H
#define LORICA_EXPERT_H

struct ggml_compute_params;
struct ggml_cgraph;
struct ggml_tensor;

/* The benchmark owns one immutable model and runs one GGML graph at a time.
 * Call init/shutdown outside the graph, before loading/closing the mapping. */
int lorica_expert_init(void);
/* Select the current graph before evaluation. Zero disables window fusion. */
void lorica_expert_window(int columns);
void lorica_expert_prefill(int columns);
/* Route only the companion's own graph through the draft projection cache. */
void lorica_draft_graph(int active);
/* Same return convention as ggml_cpu_try_fuse_ops: additional nodes consumed. */
int lorica_expert_fuse(const struct ggml_compute_params *, const struct ggml_cgraph *, int);
int lorica_expert_forward(const struct ggml_compute_params *, struct ggml_tensor *);
void lorica_expert_stats(void);
void lorica_expert_shutdown(void);

#endif
