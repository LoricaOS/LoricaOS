#ifndef LANTERN_STREAM_H
#define LANTERN_STREAM_H

#include "../interactive.h"
#include "frame.h"

/* A queued frame stays intact across a nonblocking send retry. Once sent,
 * the shell owns the pixels until it acknowledges the copy. */
struct frame_stream {
    uint32_t *pixels;
    enum { WRITABLE, QUEUED, IN_SHELL } state;
    int width, height, generation;
    int first;
};

static inline void stream_reset(struct frame_stream *s)
{
    if (s->state == QUEUED) s->state = WRITABLE;
    s->first = 1; /* A reload or resize can produce identical pixels. */
}

static inline int stream_resize(struct frame_stream *s, const lantern_msg *m)
{
    if (!lantern_size(m->x, m->y) || m->value <= s->generation) return -1;
    stream_reset(s);
    s->width = m->x;
    s->height = m->y;
    s->generation = m->value;
    return 0;
}

static inline int stream_copy(struct frame_stream *s, const uint8_t *data, size_t length, size_t stride)
{
    if (s->state != WRITABLE) {
        errno = EBUSY;
        return -1;
    }
    int changed = copy_pixels(s->pixels, L_CAPACITY, s->width, s->height, data, length, stride);
    if (changed < 0) return -1;
    if (changed || s->first) s->state = QUEUED;
    return 0;
}

static inline int stream_send(struct frame_stream *s, int fd)
{
    if (s->state != QUEUED) return 0;
    int rc = lantern_send(fd, &(lantern_msg){ .type = L_FRAME, .x = s->width,
                                             .y = s->height, .value = s->generation });
    if (rc == 1) {
        s->state = IN_SHELL;
        s->first = 0;
    }
    return rc;
}

/* Reuse the viewport only when all previous pixels are acknowledged.
 * Force a fresh paint after the save even on a visually static page. */
static inline int stream_document(struct frame_stream *s, int fd, int kind,
                                  const uint8_t *bytes, size_t size)
{
    int n = size > L_CAPACITY ? DOC_TOO_LARGE :
            !bytes || !size ? DOC_MISSING : (int)size;
    if (n > 0) {
        if (s->state != WRITABLE) return 0;
        memcpy(s->pixels,bytes,size);
        s->first = 1;
    }
    int rc = lantern_send(fd,&(lantern_msg){.type=L_DOCUMENT,.x=kind,.value=n});
    if (rc == 1 && n > 0) s->state = IN_SHELL;
    return rc;
}

static inline int stream_ack(struct frame_stream *s)
{
    if (s->state != IN_SHELL) return -1;
    s->state = WRITABLE;
    return 0;
}

#endif
