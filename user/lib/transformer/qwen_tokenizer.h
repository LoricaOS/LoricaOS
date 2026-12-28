#ifndef LORICA_QWEN_TOKENIZER_H
#define LORICA_QWEN_TOKENIZER_H

#include "transformer.h"

enum lt_qwen_prompt { QWEN_RAW, QWEN_CHAT, QWEN_FOLLOWUP };
int lt_qwen_encode(const lt_model *m, const char *prompt, uint32_t *tokens,
                   size_t *count, enum lt_qwen_prompt mode);
int lt_qwen_decode(const lt_piece *piece, char *out, size_t capacity, size_t *written);

#endif
