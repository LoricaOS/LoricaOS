// The pinned llama.cpp exposes the Qwen hyper-connection tap only in its
// C++ staging interface. Keep that interface out of the C benchmark.
#include "llama-ext.h"

extern "C" bool dflash_attention_tap(llama_context *ctx)
{
    return llama_set_embeddings_layer_inp_attn(ctx, true);
}
