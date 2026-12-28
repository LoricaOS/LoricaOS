/* Host checks against the pinned Stories and Qwen2 models. Change a private copy,
 * never the model on disk. Offsets here describe only these fixtures. */
#include "transformer.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "GGUF check failed at line %d: %s\n", __LINE__, #expr); \
    exit(1); \
} } while (0)

enum { BYTES = 19077344, BASE = 727136, MEDIUM = 39680864, LARGE = 85912992,
       QWEN = 428730208, QWEN_LARGE = 1066227232 };

struct mutation { const char *name; unsigned skip; uint32_t value; };

static void reject_edits(lt_model *m, uint8_t *data, size_t bytes, const uint8_t *base,
                         const struct mutation *edits, size_t count)
{
    CHECK(lt_parse(m, data, bytes - 1) == EINVAL);
    for (size_t i = 0; i < count; i++) {
        size_t n = strlen(edits[i].name);
        uint8_t *p = data;
        while (p+n < base && memcmp(p, edits[i].name, n))
            p++;
        p += n + edits[i].skip;
        CHECK(p + 4 <= base);
        uint32_t old;
        memcpy(&old, p, 4);
        CHECK(old != edits[i].value);
        memcpy(p, &edits[i].value, 4);
        CHECK(lt_parse(m, data, bytes) == EINVAL);
        memcpy(p, &old, 4);
    }
    CHECK(!lt_parse(m, data, bytes));
}

static void check_qwen(lt_model *m, uint8_t *data, size_t bytes)
{
    int large = bytes == QWEN_LARGE;
    const uint8_t *base = data + (large ? 5950496 : 5947744);
    CHECK(m->arch == LT_QWEN2 && m->vocab == 151936 && m->n_merges == 151387);
    CHECK(m->bos == 151643 && m->eos == 151645 && m->context == 8192);
    CHECK(m->eps == 1e-6f && m->rope_base == 1e6f && m->kv_heads == 2);
    CHECK(m->output.data == base && m->embedding.type == LC_Q4_0);
    if (large) {
        CHECK(m->dim == 1536 && m->ff == 8960 && m->n_layers == 28);
        CHECK(m->heads == 12 && m->head_dim == 128 && m->output.type == LC_Q6_K);
        CHECK(m->embedding.data == base + 191439360);
        CHECK((const uint8_t *)m->layers[0].q_bias == base + 347497984);
        CHECK((const uint8_t *)m->layers[0].k_bias == base + 345948672);
        CHECK((const uint8_t *)m->layers[0].v_bias == base + 348831232);
        CHECK(m->layers[0].k.data == base + 345949696);
        CHECK(m->layers[27].v.data == base + 875659776);
        CHECK((const uint8_t *)m->output_norm == base + 1060270592);
    } else {
        CHECK(m->dim == 896 && m->ff == 4864 && m->n_layers == 24);
        CHECK(m->heads == 14 && m->head_dim == 64 && m->output.type == LC_Q8_0);
        CHECK(m->embedding.data == base + 144643072);
        CHECK((const uint8_t *)m->layers[0].q_bias == base + 229096960);
        CHECK((const uint8_t *)m->layers[0].k_bias == base + 228580352);
        CHECK((const uint8_t *)m->layers[0].v_bias == base + 229552128);
        CHECK(m->layers[0].k.data == base + 228580864);
        CHECK(m->layers[23].v.data == base + 363926016);
        CHECK((const uint8_t *)m->output_norm == base + 422778880);
    }
    static const struct mutation edits[] = {
        {"qwen2.attention.head_count_kv", 4, 14}, {"qwen2.rope.freq_base", 4, 0},
        {"qwen2.attention.head_count", 4, 16}, {"qwen2.context_length", 4, 0},
        {"tokenizer.ggml.merges", 8, LT_MAX_MERGES + 1}, {"tokenizer.ggml.tokens", 8, 32000},
        {"blk.0.attn_q.bias", 4, 128}, {"blk.0.attn_v.bias", 12, LC_Q4_0},
        {"blk.0.attn_k.weight", 12, 896}, {"blk.23.attn_v.weight", 12, 896},
    };
    reject_edits(m, data, bytes, base, edits, sizeof(edits)/sizeof(edits[0]));
}

static void check_weights(const lt_model *m, const uint8_t *data)
{
    CHECK(m->eps == 1e-5f && m->bos == 1 && m->eos == 2);
    CHECK(m->dim == 288 && m->ff == 768 && m->context == 128 && m->n_layers == 6);
    CHECK(m->heads == 6 && m->head_dim == 48);
    const lt_piece *word = &m->pieces[9038];
    CHECK(word->type == 1 && word->len == 7 && word->score == -8779.0f);
    CHECK(!memcmp(word->data, "\xe2\x96\x81Once", 7));
    CHECK(!m->pieces[30143].len && m->pieces[31999].len == 3);
    CHECK(m->embedding.data == data + BASE && m->embedding.type == LC_Q4_0);
    CHECK((const uint8_t *)m->output_norm == data + BASE + 5184000);
    CHECK(m->output.data == data + BASE + 5185152 && m->output.type == LC_Q8_0);
    for (unsigned i = 0; i < m->n_layers; i++) {
        const lt_layer *l = &m->layers[i];
        const uint8_t *w = data + BASE + 14977152 + 562176 * i;
        CHECK(l->q.data == w && l->k.data == w + 46656 && l->v.data == w + 93312);
        CHECK(l->o.data == w + 139968 && (const uint8_t *)l->attn_norm == w + 186624);
        CHECK(l->gate.data == w + 187776 && l->down.data == w + 312192 && l->up.data == w + 436608);
        CHECK((const uint8_t *)l->ffn_norm == w + 561024);
    }
}

static void check_mixed(lt_model *m, uint8_t *data, size_t bytes)
{
    const uint8_t *base = data + (bytes == LARGE ? 731040 : 728928);
    CHECK(m->context == 1024 && m->head_dim == 64 && m->heads == m->dim / 64);
    CHECK(m->embedding.type == LC_Q4_K && m->output.type == LC_Q6_K);
    CHECK(m->output.data == base);
    CHECK(m->layers[0].v.type == LC_Q6_K && m->layers[1].v.type == LC_Q4_K);
    if (bytes == LARGE) {
        CHECK(m->dim == 768 && m->ff == 2048 && m->n_layers == 12);
        CHECK(m->layers[1].down.type == LC_Q4_K);
        CHECK(m->layers[10].down.type == LC_Q6_K);
        CHECK(m->layers[10].down.data == base + 77574144);
        CHECK(m->layers[11].down.data == base + 82119168);
    } else {
        CHECK(m->dim == 512 && m->ff == 1376 && m->n_layers == 8);
        CHECK(m->layers[0].down.type == LC_Q8_0);
        CHECK(m->layers[1].down.type == LC_Q5_0);
        CHECK(m->layers[1].down.data == base + 25452544);
    }
    /* Each mutation addresses one field in the descriptor or metadata. */
    static const struct mutation edits[] = {
        {"llama.attention.head_count_kv", 4, 1},
        {"llama.embedding_length", 4, 0},
        {"llama.feed_forward_length", 4, LT_MAX_FF + 1},
        {"llama.block_count", 4, 0xffffffff},
        {"llama.context_length", 4, LT_CONTEXT + 1},
        {"llama.rope.freq_base", 4, 0},
        {"blk.0.attn_q.weight", 20, 0xff},
    };
    reject_edits(m, data, bytes, base, edits, sizeof(edits)/sizeof(edits[0]));
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    CHECK(file && !fseek(file, 0, SEEK_END));
    long bytes = ftell(file);
    CHECK((bytes == BYTES || bytes == MEDIUM || bytes == LARGE || bytes == QWEN || bytes == QWEN_LARGE) &&
          !fseek(file, 0, SEEK_SET));
    uint8_t *data = malloc(bytes);
    lt_model *m = malloc(sizeof(*m));
    CHECK(data && m && fread(data, 1, bytes, file) == (size_t)bytes);
    CHECK(fgetc(file) == EOF && !ferror(file) && !fclose(file));
    CHECK(!lt_parse(m, data, bytes));
    if (bytes != BYTES) {
        if (bytes == QWEN || bytes == QWEN_LARGE)
            check_qwen(m, data, bytes);
        else
            check_mixed(m, data, bytes);
        free(m);
        free(data);
        puts("PASS mixed GGUF tensor types, dimensions and invalid metadata");
        return 0;
    }
    check_weights(m, data);

    /* Reorder the first two projections, including their offsets. */
    uint8_t record[59];
    memcpy(record, data + 723958, sizeof(record));
    memcpy(data + 723958, data + 724017, sizeof(record));
    memcpy(data + 724017, record, sizeof(record));
    CHECK(!lt_parse(m, data, BYTES));
    check_weights(m, data);

    CHECK(lt_parse(NULL, data, BYTES) == EINVAL);
    CHECK(lt_parse(m, NULL, BYTES) == EINVAL);
    CHECK(lt_parse(m, data + 1, BYTES - 1) == EINVAL);
    const size_t cut[] = {0, 23, 61, 466984, 595029, 723078, 723797, 727131, BASE, BYTES - 1};
    for (size_t i = 0; i < sizeof(cut) / sizeof(cut[0]); i++)
        CHECK(lt_parse(m, data, cut[i]) == EINVAL);

    const struct { size_t pos, bytes; uint64_t value; } edits[] = {
        {0, 1, 0}, {4, 4, 2}, {8, 8, 56},                         /* header */
        {24, 8, UINT64_MAX}, {57, 4, 6}, {61, 8, LT_VOCAB - 1},  /* key and array */
        {69, 8, UINT64_MAX}, {467030, 4, 0x7fc00000},            /* text and score */
        {723164, 1, 'x'}, {723292, 4, LT_VOCAB}, {723335, 4, 1}, /* architecture, ids */
        {723505, 4, 289}, {723717, 4, 0},                        /* shape and RMS */
        {723926, 4, 1}, {723930, 8, 32}, {723938, 8, 0},         /* rank and axes */
        {723946, 4, 255}, {723950, 8, 0}, {723950, 8, 1},       /* type, overlap, alignment */
        {723950, 8, UINT64_MAX - 31}, {723977, 1, 'q'},          /* offset, duplicate query */
    };
    for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); i++) {
        uint8_t old[8], *p = data + edits[i].pos;
        memcpy(old, p, edits[i].bytes);
        memcpy(p, &edits[i].value, edits[i].bytes);
        if (lt_parse(m, data, BYTES) != EINVAL) {
            fprintf(stderr, "GGUF accepted edit at byte %zu\n", edits[i].pos);
            return 1;
        }
        memcpy(p, old, edits[i].bytes);
    }
    CHECK(!lt_parse(m, data, BYTES));
    check_weights(m, data);
    free(m);
    free(data);
    puts("PASS GGUF vocabulary, tensor layout, descriptor order and invalid inputs");
    return 0;
}
