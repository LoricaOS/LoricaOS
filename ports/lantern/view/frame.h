#ifndef LANTERN_FRAME_H
#define LANTERN_FRAME_H

#include <stddef.h>
#include <stdint.h>

#ifndef LANTERN_RUNTIME
#define LANTERN_RUNTIME "/tmp"
#endif
#define FRAME_PATH LANTERN_RUNTIME "/lantern.frame"
#define ERROR_PATH LANTERN_RUNTIME "/lantern.error"
#define CANCEL_PATH LANTERN_RUNTIME "/lantern.cancel"

/* One 256-page ramfs file including the wire header. */
static inline int frame_fits(uint32_t width, uint32_t height)
{
    return width && height && width <= (256u * 4096u - 16u) / 4u / height;
}

/* Flatten premultiplied BGRA over white. A complete, initialized output
 * buffer is required. Return 1 for changed pixels, 0 if equal, -1 on error.
 * Padding is optional after the final source row. */
int copy_pixels(void *output, size_t capacity, uint32_t width, uint32_t height,
                const uint8_t *pixels, size_t size, size_t stride);
int publish_frame(const char *path, uint32_t width, uint32_t height,
                  const uint8_t *pixels, size_t size, size_t stride);
int publish_error(const char *path, const char *message);

#endif
