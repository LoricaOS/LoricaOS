#include "read_frame.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t read_le32(const unsigned char *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static enum frame_state decode(FILE *fp, frame_t *frame, char *error)
{
    unsigned char header[16];
    if (fread(header, 1, sizeof(header), fp) != sizeof(header) ||
        memcmp(header, "LANTERN1", 8)) {
        strcpy(error, "Invalid frame header");
        return FAILED;
    }

    uint32_t w = read_le32(header + 8), h = read_le32(header + 12);
    if (!w || !h || w > 4096 || h > 4096 || w * h > 4096 * 2160) {
        strcpy(error, "Unsupported frame dimensions");
        return FAILED;
    }

    uint32_t *pixels = malloc(w * h * sizeof(*pixels));
    if (!pixels) {
        strcpy(error, "Out of memory while loading the frame");
        return FAILED;
    }

    /* The x86-64 guest and WPE producer use little-endian BGRA. Lumen
     * reserves intermediate alpha values for light passing through glass. */
    if (fread(pixels, sizeof(*pixels), w * h, fp) != w * h ||
        fgetc(fp) != EOF || ferror(fp)) {
        free(pixels);
        strcpy(error, "Incomplete or oversized frame");
        return FAILED;
    }
    for (uint32_t i = 0; i < w * h; i++) {
        if ((pixels[i] >> 24) != 255) {
            free(pixels);
            strcpy(error, "The frame contains transparent pixels");
            return FAILED;
        }
    }
    *frame = (frame_t){ (int)w, (int)h, pixels };
    return RECEIVED;
}

enum frame_state frame_read(const char *path, const char *error_path,
                            frame_t *frame, char error[ERROR_CAP])
{
    if (error_path) {
        FILE *msg = fopen(error_path, "r");
        if (msg) {
            if (fgets(error, ERROR_CAP, msg))
                error[strcspn(error, "\r\n")] = 0;
            else
                error[0] = 0;
            fclose(msg);
            if (!error[0]) strcpy(error, "The renderer stopped without a message");
            return FAILED;
        }
        if (errno != ENOENT) {
            snprintf(error, ERROR_CAP, "Cannot read renderer status (%s)", strerror(errno));
            return FAILED;
        }
    }

    FILE *fp = fopen(path, "rb");
    if (!fp) {
        if (errno == ENOENT && error_path) return WAITING;
        snprintf(error, ERROR_CAP, "Cannot open the frame (%s)", strerror(errno));
        return FAILED;
    }
    enum frame_state state = decode(fp, frame, error);
    fclose(fp);
    return state;
}
