/* One Qwen4 DFlash2 companion, one target sequence. The GGUF contains
 * the learned projections, convolutional decoder and selector. The
 * embedding table comes from ctx_other. Full-vocabulary drafts also
 * share its output projection. Tiered drafts use their own output rows
 * and map their scores back to the target vocabulary through d2t. */
#ifndef LORICA_DFLASH_RUN_H
#define LORICA_DFLASH_RUN_H

#include "dflash-selector.h"

extern bool dflash_attention_tap(struct llama_context *ctx);

struct dflash_model {
    struct llama_model *net;
    int block, top_k, width, vocab;
    llama_token mask;
    uint32_t layers;
};

struct dflash_run {
    struct llama_context *ctx;
    struct llama_batch_ext *batch;
    llama_memory_t memory;
    int committed;
};

static bool dflash_load(struct dflash_model *d, const char *path,
                        struct llama_model_params params, int vocab)
{
    char value[64];
    uint64_t start = now_ns();
    d->net = llama_model_load_from_file(path, params);
    if (!d->net || llama_model_dflash_variant(d->net) != LLAMA_DFLASH_VARIANT_DFLASH2)
        return false;
    const struct llama_vocab *dv = llama_model_get_vocab(d->net);
    if (!dv || llama_vocab_n_tokens(dv) != vocab)
        return false;
    d->vocab = vocab;
    d->top_k = llama_model_dflash_selector_top_k(d->net);
    d->width = llama_model_n_embd(d->net);
    d->mask = llama_vocab_mask(dv);
    d->layers = llama_model_target_layer_ids_n(d->net);
    int len = llama_model_meta_val_str(d->net, "dflash.block_size", value, sizeof(value));
    if (len <= 0 || len >= (int)sizeof(value))
        return false;
    d->block = number(value, 2, BATCH);
    if (d->block < 2 || d->top_k < 1 || d->mask < 0 || d->mask >= vocab || !d->layers ||
        (int64_t)d->top_k * (1 + (int64_t)d->top_k) > d->width ||
        llama_model_meta_val_str(d->net, "dflash.target_feature_tap", value, sizeof(value)) < 0 ||
        strcmp(value, "attn_input") ||
        llama_model_meta_val_str(d->net, "dflash.attention.causal", value, sizeof(value)) < 0 ||
        strcmp(value, "true"))
        return false;
    printf("[DFLASH] block=%d top_k=%d layers=%u mask=%d load_ns=%" PRIu64 "\n",
           d->block, d->top_k, d->layers, d->mask, now_ns() - start);
    return true;
}

static bool dflash_init(struct dflash_run *r, const struct dflash_model *d,
                        struct llama_context *target, struct llama_context_params cp)
{
    const int32_t *ids = llama_model_target_layer_ids(d->net);
    if (!ids || !dflash_attention_tap(target))
        return false;
    /* The shared layer buffer stores rows in ascending layer order. */
    for (uint32_t i = 0; i < d->layers; ++i) {
        if (ids[i] < 0 || ids[i] >= llama_model_n_layer(llama_get_model(target)) ||
            (i && ids[i] <= ids[i-1]))
            return false;
        llama_set_embeddings_layer_inp(target, (uint32_t)ids[i], true);
    }
    llama_set_embeddings_layer_inp_dev(target, true);
    cp.ctx_other = target;
    cp.n_rs_seq = 0;
    cp.n_outputs_max = cp.n_outputs_max_per_seq = BATCH;
    r->ctx = llama_init_from_model(d->net, cp);
    if (!r->ctx || !llama_supports_embd_row(r->ctx))
        return false;
    llama_set_causal_attn(r->ctx, true);
    llama_set_embeddings_nextn(r->ctx, true, false);
    r->batch = llama_batch_ext_init(r->ctx);
    r->memory = llama_get_memory(r->ctx);
    return r->batch && r->memory;
}

/* Scope the draft projection cache to the masked decoder only. Injection
 * also runs outside target verification, but never projects the draft head.
 * A backend can queue work, so finish the graph before changing its mode. */
static int dflash_decode(struct dflash_run *r, bool masked)
{
#ifdef LORICA_Q4_GPU
    lorica_draft_graph(masked);
#else
    (void)masked;
#endif
    int status = llama_process(r->ctx, LLAMA_PROCESS_TYPE_DECODE, r->batch);
#ifdef LORICA_Q4_GPU
    llama_synchronize(r->ctx);
    lorica_draft_graph(0);
#endif
    return status;
}

/* Only the leading accepted rows of the *last* target batch are valid.
 * For a partial acceptance this includes the old anchor, not the first
 * rejected candidate. The correction is the next anchor, at position pos. */
static bool dflash_commit(struct dflash_run *r, int pos)
{
    int rows = pos - r->committed;
    if (rows < 1 || rows > BATCH || llama_memory_seq_pos_max(r->memory, 0) != r->committed-1)
        return false;
    llama_batch_ext_clear(r->batch);
    for (int i = 0; i < rows; ++i) {
        llama_pos p = r->committed + i, axes[4] = {p, p, p, 0};
        if (llama_batch_ext_add_embd_row(r->batch, 0, i) != i ||
            !llama_batch_ext_set_pos(r->batch, i, axes) ||
            !llama_batch_ext_set_output_logits(r->batch, i, false))
            return false;
    }
    if (dflash_decode(r, false) ||
        llama_memory_seq_pos_max(r->memory, 0) != pos-1)
        return false;
    r->committed = pos;
    return true;
}

static int dflash_predict(struct dflash_run *r, const struct dflash_model *d,
                          llama_token anchor, int limit, llama_token *out)
{
    /* Keep the trained block shape even when the requested tail is short.
     * The selector walks at most limit rows after the known anchor. */
    llama_batch_ext_clear(r->batch);
    for (int i = 0; i < d->block; ++i) {
        llama_pos pos = r->committed + i;
        if (llama_batch_ext_add_token(r->batch, 0, i ? d->mask : anchor) != i ||
            !llama_batch_ext_set_pos(r->batch, i, &pos) ||
            !llama_batch_ext_set_output_logits(r->batch, i, false))
            return -1;
    }
    if (dflash_decode(r, true))
        return -1;
    if (limit >= d->block)
        limit = d->block-1;
    const float *rows = llama_get_embeddings_nextn(r->ctx);
    int k = dflash_select(rows, d->width, d->top_k, d->vocab, limit, 0.5f, out);
    /* Never carry the noise block over as confirmed KV entries. */
    if (!llama_memory_seq_rm(r->memory, 0, r->committed, -1) ||
        llama_memory_seq_pos_max(r->memory, 0) != r->committed-1)
        return -1;
    return k;
}

#endif
