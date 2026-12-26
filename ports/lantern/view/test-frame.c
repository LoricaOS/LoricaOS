/* Host test of our WPEImage-to-Lumen conversion. No engine or display. */
#include "frame.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
    const uint8_t padded[] = {
        0xaa, 0xbb, 0xcc, 255, 1, 2, 3, 255, 99, 99, 99, 99,
        0, 0, 0, 0, 0, 16, 32, 128
    };
    const uint8_t expected[] = {
        'L','A','N','T','E','R','N','1', 2,0,0,0, 2,0,0,0,
        0xaa,0xbb,0xcc,255, 1,2,3,255,
        255,255,255,255, 127,143,159,255
    };
    assert(frame_fits(640,400));
    assert(!frame_fits(800,600));
    assert(!frame_fits(UINT32_MAX, UINT32_MAX));
    assert(!frame_fits(0,1));

    /* Live views share a single buffer. Keep duplicate frames out of IPC
     * and reject incomplete data before changing even the first scanline. */
    uint8_t live[16] = {0};
    assert(copy_pixels(live, sizeof live, 2, 2, padded, sizeof padded, 12) == 1);
    assert(!memcmp(live, expected + 16, sizeof live));
    assert(copy_pixels(live, sizeof live, 2, 2, padded, sizeof padded, 12) == 0);
    live[15] = 0;
    assert(copy_pixels(live, sizeof live, 0, 2, padded, sizeof padded, 12) == -1);
    assert(copy_pixels(live, sizeof live, 2, 0, padded, sizeof padded, 12) == -1);
    assert(copy_pixels(live, SIZE_MAX, UINT32_MAX, UINT32_MAX, padded, SIZE_MAX, SIZE_MAX) == -1);
    assert(copy_pixels(live, sizeof live - 1, 2, 2, padded, sizeof padded, 12) == -1);
    assert(copy_pixels(live, sizeof live, 2, 2, padded, sizeof padded - 1, 12) == -1);
    assert(live[15] == 0);
    assert(copy_pixels(live, sizeof live, 2, 2, padded, sizeof padded, 12) == 1);
    assert(!memcmp(live, expected + 16, sizeof live));

    /* A failure must never replace a previously published complete frame. */
    const char *path = "preview";
    assert(!publish_frame(path, 2, 2, padded, sizeof padded, 12));
    assert(publish_frame(path, 800, 600, padded, sizeof padded, 12) == -1);
    assert(publish_frame(path, 2, 2, padded, sizeof padded - 1, 12) == -1);
    assert(publish_frame(path, 2, 2, padded, sizeof padded, 7) == -1);
    assert(publish_frame(path, 2, 2, padded, sizeof padded, SIZE_MAX) == -1);
    assert(publish_frame(path, 2, 2, NULL, sizeof padded, 12) == -1);
    assert(publish_frame("missing/preview", 2, 2, padded, sizeof padded, 12) == -1);

    FILE *fp = fopen(path, "rb");
    uint8_t actual[sizeof expected + 1];
    assert(fp);
    assert(fread(actual, 1, sizeof actual, fp) == sizeof expected);
    assert(!memcmp(actual, expected, sizeof expected));
    assert(!fclose(fp));
    assert(!publish_error(path, "Load failed"));
    fp = fopen(path, "rb");
    assert(fp);
    assert(fread(actual, 1, sizeof actual, fp) == 11);
    assert(!memcmp(actual, "Load failed", 11));
    assert(!fclose(fp));
    assert(!unlink(path));
    puts("Lantern frame contract passed");
    return 0;
}
