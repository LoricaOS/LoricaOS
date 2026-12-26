#include "read_frame.h"
#include "../view/frame.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char file[] = "guest.frame";
static const char msg[] = "guest.error";

static void reject(const unsigned char *data, size_t n)
{
    FILE *f = fopen(file, "wb");
    assert(f && fwrite(data, 1, n, f)==n && !fclose(f));
    frame_t frame = {0};
    char error[ERROR_CAP] = {0};
    assert(frame_read(file, msg, &frame, error)==FAILED);
    assert(!frame.pixels && error[0]);
}

int main(int argc, char **argv)
{
    assert(argc == 2 && !chdir(argv[1]));
    frame_t frame = {0};
    char error[ERROR_CAP] = {0};
    assert(frame_read(file, msg, &frame, error)==WAITING);
    assert(frame_read(file, NULL, &frame, error)==FAILED);

    /* Test the actual renderer publisher, including padding and transparency.
     * BGRA blue, red, 50% premultiplied green, transparent black. */
    const unsigned char image[20] = {
        255,0,0,255, 0,0,255,255, 9,9,9,9,
        0,128,0,128, 0,0,0,0
    };
    const uint32_t expected[] = {0xff0000ff,0xffff0000,0xff7fff7f,0xffffffff};
    assert(!publish_frame(file, 2, 2, image, sizeof(image), 12));
    assert(frame_read(file, msg, &frame, error)==RECEIVED);
    assert(frame.width==2 && frame.height==2);
    assert(!memcmp(frame.pixels, expected, sizeof(expected)));
    free(frame.pixels);
    frame = (frame_t){0};

    /* A renderer error takes precedence over any leftover frame. */
    assert(!publish_error(msg, "Network error\nmore details"));
    assert(frame_read(file, msg, &frame, error)==FAILED && !frame.pixels);
    assert(!strcmp(error, "Network error"));
    assert(!unlink(msg));

    unsigned char raw[21] = "LANTERN1";
    raw[8] = raw[12] = 1;
    raw[19] = 255;
    for (size_t n=0; n<20; ++n) reject(raw, n);
    reject(raw, sizeof(raw));
    raw[0] = 'Z';
    reject(raw, 20);
    raw[0] = 'L';
    raw[19] = 127;
    reject(raw, 20);
    raw[19] = 255;
    raw[12] = 0;
    reject(raw, 20);
    memset(raw+8, 255, 8);
    reject(raw, 20);

    size_t count = 640*400;
    uint32_t *source = malloc(sizeof(*source)*count);
    assert(source);
    for (size_t i=0; i<count; ++i) source[i] = 0xff000000u | (uint32_t)i;
    assert(!publish_frame(file, 640, 400, (unsigned char *)source, count*4, 640*4));
    assert(frame_read(file, msg, &frame, error)==RECEIVED);
    assert(frame.width==640 && frame.height==400);
    assert(!memcmp(source, frame.pixels, sizeof(*source)*count));
    free(source);
    free(frame.pixels);
    puts("Lantern frame transport passed, including 256000 pixels checked");
}
