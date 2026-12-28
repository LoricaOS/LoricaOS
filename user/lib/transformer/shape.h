#ifndef LORICA_TRANSFORMER_SHAPE_H
#define LORICA_TRANSFORMER_SHAPE_H

#include "transformer.h"
#include <math.h>

/* Each contiguous group of query heads shares one key/value head. */
static inline int lt_valid_shape(const lt_model *m)
{
    return m->arch <= LT_QWEN2 && m->vocab && m->vocab <= LT_MAX_VOCAB &&
           m->dim && m->dim <= LT_MAX_DIM && m->ff && m->ff <= LT_MAX_FF &&
           m->n_layers && m->n_layers <= LT_MAX_LAYERS &&
           m->context && m->context <= LT_CONTEXT &&
           m->heads && !(m->dim % m->heads) && m->kv_heads && !(m->heads % m->kv_heads) &&
           (m->arch == LT_QWEN2 || (m->kv_heads == m->heads &&
            m->n_layers <= 16 && m->dim <= 1024 && m->ff <= 4096 &&
            m->context <= 2048 && m->vocab == LT_VOCAB)) &&
           m->head_dim == m->dim / m->heads && !(m->head_dim % 2) &&
           isfinite(m->rope_base) && m->rope_base > 0 &&
           isfinite(m->eps) && m->eps > 0;
}

#endif
