/* Part of ports/llama/expert-test.c. Exercise the actual multicolumn loop
 * and compare every row against GGML, including the nonresident tail. */
static void draft_matrix(int rows)
{
    prepare(HIDDEN, rows, 0);
    free(x.data);
    free(dst.data);
    x = tensor(GGML_TYPE_F32, HIDDEN, 8, 1);
    dst = tensor(GGML_TYPE_F32, rows, 8, 1);
    dst.op = GGML_OP_MUL_MAT;
    dst.src[0] = &w;
    dst.src[1] = &x;
    for (int i = 0; i < HIDDEN*8; ++i)
        ((float *)x.data)[i] = sinf(i*0.0011f);
}

static void exercise_draft(void)
{
    struct ggml_compute_params p = { .wdata = scratch, .wsize = sizeof scratch, .nth = 1 };
    draft_matrix(6144);
    lorica_draft_graph(1);
    /* Without a GPU lease, use the same CPU reduction for each column. */
    exercise(0, 3, 0);
    assert(!count && !draft.uploads && !draft.hits);
    assert(lorica_expert_init());
    p.wsize = ggml_row_size(GGML_TYPE_Q8_0, HIDDEN)*8 - 1;
    assert(!lorica_expert_forward(&p, &dst));
    p.wsize = sizeof scratch;
    dst.src[2] = &x;
    assert(!lorica_expert_forward(&p, &dst));
    dst.src[2] = NULL;
    exercise(0, 1, 0);
    if (!LORICA_Q4_DRAFT_GPU) {
        assert(!count && !draft.uploads && !draft.hits);
        lorica_expert_shutdown();
        cleanup();
        return;
    }
    assert(draft.uploads == 1 && draft.hits == 7 && draft.layer_tiles == 8);
    struct ggml_tensor alternate = weights(HIDDEN, 6144, 0, 0.51f);
    struct ggml_tensor swap = w;
    w = alternate;
    exercise(0, 1, 0);
    w = swap;
    exercise(0, 1, 0);
    assert(draft.uploads == 3 && draft.hits == 29 && draft.layer_tiles == 32 && !draft.heads);
    exercise(0, 5, 0);

    /* A short device batch poisons the first result with NaN. Correct
     * output requires CPU recomputation, including all later columns. */
    fail = 2;
    exercise(0, 1, 0);
    assert(cache.error == EIO);
    uint64_t hits = draft.hits;
    exercise(0, 1, 0);
    assert(draft.hits == hits);
    fail = 0;
    lorica_expert_shutdown();
    assert(!draft_active && !count && !draft.hits && !draft.uploads);
    ggml_backend_buffer_free(alternate.buffer);
    free(alternate.data);
    cleanup();

    assert(lorica_expert_init());
    draft_matrix(40282);
    cache.output = &p; /* target head belongs to a different matrix */
    lorica_expert_window(8);
    assert(!lorica_expert_forward(&p, &dst));
    lorica_draft_graph(1);
    assert(!cache.window);
    exercise(0, 1, 0);
    assert(cache.output == &p && !cache.tiles[0] && draft.output[0] && draft.head == w.data);
    assert(draft.uploads == 1 && draft.hits == 7 && draft.heads == 8 && !draft.layer_tiles);
    exercise(0, 5, 0);
    assert(draft.heads == cache.dense_hits + cache.dense_inserts);
#ifdef LORICA_Q4_CHECK
    assert(cache.verified[2] == draft.heads && cache.worst[2] == 0);
#endif
    lorica_draft_graph(0);
    assert(!lorica_expert_forward(&p, &dst));
    lorica_expert_shutdown();
    assert(!draft.head && !draft.output[0] && !count);
#ifdef LORICA_Q4_Q8_WINDOW
    /* Warm the same 41-tile head as the target so the whole prefix is
     * resident. Both windows fit in six submissions instead of one per
     * column. exercise() checks every result, including the CPU tail. */
    assert(lorica_expert_init());
    dense_columns(1);
    exercise(0, 1, 0);
    assert(count == DRAFT_HEAD && DRAFT_HEAD == 41);
    dense_columns(9);
    exercise(0, 1, 0);
    assert(cache.vocab_tiles == 41*9 && cache.dense_calls == 6);
    dense_columns(8);
    lorica_draft_graph(1);
    exercise(0, 1, 0);
    assert(draft.heads == 41*8 && !draft.uploads && cache.dense_calls == 12);
    /* A short third submission must preserve the first two complete
     * strips, redo the damaged output and cover all remaining rows. */
    delay_failure = 2;
    fail = 2;
    exercise(0, 1, 0);
    assert(cache.error == EIO && draft.heads == 41*8 + 128 && cache.dense_calls == 14);
    fail = 0;
    lorica_expert_shutdown();
#endif
    cleanup();
}
