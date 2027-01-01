/* Included by expert.c. The target and its DFlash2 companion are immutable
 * for one projection lease. Keep the two vocabulary heads distinct, even
 * if the draft tier happens to have the same dimensions as the target. */
#ifndef LORICA_DFLASH_GPU_H
#define LORICA_DFLASH_GPU_H

#ifndef LORICA_Q4_DRAFT_GPU
#define LORICA_Q4_DRAFT_GPU 1
#endif

enum {
    /* The first Qwen4 tier has 40,282 rows. Keep complete tiles only. */
    DRAFT_HEAD = 40282 / DENSE_ROWS,
    DRAFT_FFN = DRAFT_TILES - DRAFT_HEAD,
};
_Static_assert(DRAFT_FFN > 0, "budget for draft feed-forward projections");

static int draft_active;
static struct {
    const void *head;
    uint32_t output[DRAFT_HEAD];
    const void *layers[DRAFT_FFN];
    uint32_t ffn[DRAFT_FFN];
    uint64_t hits, uploads, heads, layer_tiles;
} draft;

void lorica_draft_graph(int active)
{
    /* The graph owner switches modes only between synchronized graphs.
     * A draft must never inherit a target verification window. */
    lorica_expert_window(0);
    draft_active = active;
}

static void draft_clear(void)
{
    draft_active = 0;
    memset(&draft, 0, sizeof draft);
}

static void draft_stats(void)
{
    if (draft.uploads || draft.hits)
        printf("[Q8-DRAFT] hits=%" PRIu64 " uploads=%" PRIu64 " heads=%" PRIu64
               " layers=%" PRIu64 "\n", draft.hits, draft.uploads, draft.heads, draft.layer_tiles);
}

/* Only worker zero assigns handles. Reserve consecutive slots for each
 * feed-forward matrix so one batch can process the entire resident prefix.
 * A matrix that does not fit is computed on CPU, as are partial tiles. */
static uint32_t *draft_handles(const struct ggml_tensor *w, unsigned *capacity)
{
    unsigned tiles = w->ne[1] / dense_rows(w);
    if (w->ne[1] >= 32768) {
        if (w->data == cache.output) {
            *capacity = tiles < TILES ? tiles : TILES;
            return cache.tiles;
        }
        if (!draft.head)
            draft.head = w->data;
        if (draft.head != w->data)
            return NULL;
        *capacity = tiles < DRAFT_HEAD ? tiles : DRAFT_HEAD;
        return draft.output;
    }
    for (unsigned i = 0; i < DRAFT_FFN; ++i) {
        if (draft.layers[i] && draft.layers[i] != w->data)
            continue;
        unsigned count = 0;
        while (count < tiles && i + count < DRAFT_FFN &&
               (!draft.layers[i+count] || draft.layers[i+count] == w->data))
            draft.layers[i+count++] = w->data;
        *capacity = count;
        return draft.ffn + i;
    }
    return NULL;
}

static bool draft_shape(const struct ggml_tensor *w)
{
#ifdef LORICA_Q4_EXTENDED
    if ((w->ne[0] == 6144 || w->ne[0] == HIDDEN) && w->ne[1] == 2048)
        return true;
#endif
    return w->ne[0] == HIDDEN && w->ne[1] >= 4096;
}

/* Only the masked draft block enters this path. The K/V injection graph,
 * selector codebooks, convolution, and other shapes stay with GGML. */
static int draft_forward(const struct ggml_compute_params *p, struct ggml_tensor *dst)
{
    const struct ggml_tensor *w = dst->src[0], *x = dst->src[1];
    if (p->use_ref || !p->wdata || dst->op != GGML_OP_MUL_MAT || !w || !x ||
        !w->buffer || w->extra || dst->src[2] || !w->data || !x->data || !dst->data ||
        w->type != GGML_TYPE_Q8_0 || x->type != GGML_TYPE_F32 || dst->type != GGML_TYPE_F32 ||
        !draft_shape(w) || x->ne[0] != w->ne[0] || dst->ne[0] != w->ne[1] ||
        w->ne[1] > INT32_MAX/CHAIN_TOKENS ||
        x->ne[1] < 2 || x->ne[1] > CHAIN_TOKENS ||
        dst->ne[1] != x->ne[1] || w->ne[2] != 1 || w->ne[3] != 1 ||
        x->ne[2] != 1 || x->ne[3] != 1 || dst->ne[2] != 1 || dst->ne[3] != 1 ||
        !ggml_is_contiguous(w) || !ggml_is_contiguous(x) || !ggml_is_contiguous(dst) ||
        ggml_backend_buffer_get_usage(w->buffer) != GGML_BACKEND_BUFFER_USAGE_WEIGHTS ||
        !ggml_backend_buffer_is_host(w->buffer) ||
        p->wsize < ggml_row_size(GGML_TYPE_Q8_0, w->ne[0])*x->ne[1])
        return 0;

    uint32_t *tiles = NULL;
    unsigned capacity = 0;
    uint64_t before = 0;
    if (LORICA_Q4_DRAFT_GPU && !p->ith && cache.enabled && !cache.error) {
        tiles = draft_handles(w, &capacity);
        before = cache.dense_inserts;
    }
    /* The reference executable uses the same column packing and dot
     * reduction without device handles. The selector inputs must
     * not depend on how many tiles happened to reach VRAM this request. */
    unsigned done = dense_window(p, dst, tiles, capacity, tiles && tiles != cache.tiles);
    if (!p->ith && done) {
        uint64_t added = cache.dense_inserts - before;
        draft.uploads += added;
        draft.hits += done - added;
        if (w->ne[1] >= 32768)
            draft.heads += done;
        else
            draft.layer_tiles += done;
    }
    return 1;
}
#endif
