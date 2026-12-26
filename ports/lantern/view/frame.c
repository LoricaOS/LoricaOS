#include "frame.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Keep partial writes out of the Lumen reader's path. */
static int publish(const char *path, const void *data, size_t size)
{
    char name[256];
    int n = snprintf(name, sizeof name, "%s.XXXXXX", path);
    if (n < 0 || (size_t)n >= sizeof name) {
        errno = ENAMETOOLONG;
        return -1;
    }
    int fd = mkstemp(name);
    if (fd < 0)
        return -1;
    const uint8_t *p = data;
    while (size) {
        ssize_t written = write(fd, p, size);
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0) {
            int saved = written ? errno : EIO;
            close(fd);
            unlink(name);
            errno = saved;
            return -1;
        }
        size -= written;
        p += written;
    }
    if (close(fd) || rename(name, path)) {
        int saved = errno;
        unlink(name);
        errno = saved;
        return -1;
    }
    return 0;
}

int publish_error(const char *path, const char *message)
{
    return publish(path, message, strlen(message));
}

int copy_pixels(void *output, size_t capacity, uint32_t width, uint32_t height,
                const uint8_t *pixels, size_t size, size_t stride)
{
    /* Only published files have the ramfs limit. Interactive views are
     * bounded by the shared mapping, including for non-square restores. */
    if (!output || !pixels || !width || !height || width > capacity / 4 / height) {
        errno = EINVAL;
        return -1;
    }
    size_t row = (size_t)width * 4;
    if (stride < row || size < row || height - 1 > (size - row) / stride) {
        errno = EINVAL;
        return -1;
    }

    int changed = 0;
    for (size_t y = 0; y < height; ++y) {
        const uint8_t *src = pixels + stride * y;
        uint8_t *dst = (uint8_t *)output + row * y;
        for (size_t x = 0; x < row; x += 4) {
            uint8_t pixel[4];
            memcpy(pixel, src + x, 4);
            if (pixel[3] != 255) {
                unsigned white = 255 - pixel[3];
                for (unsigned c = 0; c < 3; ++c) {
                    unsigned value = pixel[c] + white;
                    pixel[c] = value > 255 ? 255 : value;
                }
                pixel[3] = 255;
            }
            if (memcmp(dst + x, pixel, 4)) {
                memcpy(dst + x, pixel, 4);
                changed = 1;
            }
        }
    }
    return changed;
}

int publish_frame(const char *path, uint32_t width, uint32_t height,
                  const uint8_t *pixels, size_t size, size_t stride)
{
    if (!frame_fits(width, height)) {
        errno = EINVAL;
        return -1;
    }
    size_t length = 16 + 4 * width * height;
    uint8_t *frame = calloc(length, 1);
    if (!frame)
        return -1;
    memcpy(frame, "LANTERN1", 8);
    for (unsigned i = 0; i < 4; ++i) {
        frame[8 + i] = width >> (8 * i);
        frame[12 + i] = height >> (8 * i);
    }
    if (copy_pixels(frame + 16, length - 16, width, height, pixels, size, stride) < 0) {
        free(frame);
        return -1;
    }
    int result = publish(path, frame, length);
    free(frame);
    return result;
}
