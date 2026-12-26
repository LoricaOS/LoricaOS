#ifndef LANTERN_READ_FRAME_H
#define LANTERN_READ_FRAME_H

#include <stdint.h>

typedef struct {
    int width, height;
    uint32_t *pixels;
} frame_t;

enum frame_state { WAITING, RECEIVED, FAILED };
enum { ERROR_CAP = 240 };

/* One snapshot per request. On RECEIVED the caller owns frame->pixels.
 * A NULL error_path selects an explicitly supplied fixture, which must exist. */
enum frame_state frame_read(const char *path, const char *error_path,
                            frame_t *frame, char error[ERROR_CAP]);

#endif
