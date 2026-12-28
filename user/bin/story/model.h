#ifndef STORY_MODEL_H
#define STORY_MODEL_H

#include "transformer.h"

int story_load(lt_model **out, const char *path);
void story_free(lt_model *model);
/* Aegis projection formats in syscall order. */
enum { STORY_Q4, STORY_FP32, STORY_Q4_K, STORY_Q6_K, STORY_Q8, STORY_FORMATS };
/* Use one zero-initialized device for the active model. Sessions can share
 * its resident tiles sequentially. Counters accumulate across sessions. */
typedef struct {
    const lt_model *model;
    struct story_weights *weights;
    unsigned completed, calls, formats[STORY_FORMATS], uploads;
    unsigned prefill_batches, prefill_rows, selected;
    size_t bytes;
} story_gpu;

int story_gpu_enable(story_gpu *gpu, lt_session *session, const lt_model *model);
/* Destroy after the last session. A failed release leaves the handles intact
 * so the caller can retry it. */
int story_gpu_destroy(story_gpu *gpu);

#endif
