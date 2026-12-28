#include "stream.h"

#include <assert.h>
#include <stdio.h>

/* Host Unix datagrams preserve packet boundaries on macOS and Linux. */
int main(void)
{
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
    static uint32_t shared[L_CAPACITY / 4], source[L_CAPACITY / 4];
    struct frame_stream stream = { .pixels = shared, .width = L_WIDTH, .height = L_HEIGHT };
    const uint8_t *data = (const uint8_t *)source;
    const size_t stride = L_WIDTH * 4;
    lantern_msg msg;
    memset(source, 255, L_BYTES);
    stream_reset(&stream);
    assert(stream_copy(&stream, data, L_BYTES, stride) == 0);
    assert(stream_ack(&stream) == -1);
    assert(stream_send(&stream, -1) == -1);
    assert(stream.state == QUEUED);

    /* A new load supersedes a blocked, unsent frame. No pixels from the
     * previous document can be announced after the navigation change. */
    stream_reset(&stream);
    assert(stream_send(&stream, pair[0]) == 0);
    assert(lantern_recv(pair[1], &msg) == 0);
    assert(stream_copy(&stream, data, L_BYTES, stride) == 0);
    assert(stream_send(&stream, pair[0]) == 1);
    assert(lantern_recv(pair[1], &msg) == 1 && msg.type == L_FRAME);
    assert(!memcmp(shared, source, L_BYTES));

    /* While the shell holds the previous frame, a navigation and another
     * render cannot overwrite the buffer or signal a second frame. */
    stream_reset(&stream);
    source[0] = 0xff102030;
    assert(stream_copy(&stream, data, L_BYTES, stride) == -1 && errno == EBUSY);
    assert(shared[0] == UINT32_MAX);
    assert(stream_send(&stream, pair[0]) == 0);
    assert(lantern_recv(pair[1], &msg) == 0);
    assert(lantern_send(pair[1], &(lantern_msg){ .type = L_ACK }) == 1);
    assert(lantern_recv(pair[0], &msg) == 1 && msg.type == L_ACK);
    assert(stream_ack(&stream) == 0);
    assert(stream_ack(&stream) == -1);
    assert(stream_copy(&stream, data, L_BYTES, stride) == 0);
    assert(stream_send(&stream, pair[0]) == 1);
    assert(lantern_recv(pair[1], &msg) == 1 && msg.type == L_FRAME);
    assert(!memcmp(shared, source, L_BYTES));
    assert(stream_ack(&stream) == 0);

    /* Deduplicate idle snapshots but always deliver a first frame on
     * reload, even when the page looks the same. */
    for (int i = 0; i < 100; ++i) {
        assert(stream_copy(&stream, data, L_BYTES, stride) == 0);
        assert(stream_send(&stream, pair[0]) == 0);
    }
    assert(lantern_recv(pair[1], &msg) == 0);
    stream_reset(&stream);
    assert(stream_copy(&stream, data, L_BYTES, stride) == 0);
    assert(stream_send(&stream, pair[0]) == 1);
    assert(lantern_recv(pair[1], &msg) == 1 && msg.type == L_FRAME);
    assert(msg.x == L_WIDTH && msg.y == L_HEIGHT && msg.value == 0);

    /* A maximize/restore burst changes the generation even when the
     * shell still owns an identical frame of the same dimensions. */
    lantern_msg large = { .type = L_RESIZE, .x = 1280, .y = 720, .value = 1 };
    lantern_msg restore = { .type = L_RESIZE, .x = L_WIDTH, .y = L_HEIGHT, .value = 2 };
    assert(stream_resize(&stream, &large) == 0);
    assert(stream_copy(&stream, data, sizeof source, large.x * 4) == -1 && errno == EBUSY);
    assert(shared[L_WIDTH * L_HEIGHT] == 0);
    assert(stream_resize(&stream, &restore) == 0);
    assert(stream.state == IN_SHELL && stream.first);
    assert(stream_send(&stream, pair[0]) == 0);
    assert(lantern_recv(pair[1], &msg) == 0);
    assert(stream_ack(&stream) == 0);
    assert(!memcmp(shared, source, L_BYTES));
    assert(stream_copy(&stream, data, L_BYTES, stride) == 0);
    assert(stream_send(&stream, pair[0]) == 1);
    assert(lantern_recv(pair[1], &msg) == 1 && msg.type == L_FRAME);
    assert(msg.x == L_WIDTH && msg.y == L_HEIGHT && msg.value == 2);
    assert(stream_ack(&stream) == 0);

    /* Stale or invalid requests must leave a blocked frame intact.
     * A valid resize discards it before an IPC retry. */
    source[0] = 0xffaabbcc;
    assert(stream_copy(&stream, data, L_BYTES, stride) == 0);
    assert(stream.state == QUEUED);
    assert(stream_resize(&stream, &large) == -1);
    assert(stream_resize(&stream, &restore) == -1);
    large = (lantern_msg){ .type = L_RESIZE, .x = 2048, .y = 1025, .value = 3 };
    assert(stream_resize(&stream, &large) == -1);
    assert(stream.state == QUEUED && stream.generation == 2);
    assert(stream.width == L_WIDTH && stream.height == L_HEIGHT);
    large.y = 1024;
    assert(stream_resize(&stream, &large) == 0);
    assert(stream_send(&stream, pair[0]) == 0);
    assert(lantern_recv(pair[1], &msg) == 0);

    /* A full-size interactive buffer can exceed the ramfs file limit.
     * Truncated input must not change even the first pixel. */
    memset(source, 255, sizeof source);
    source[L_CAPACITY / 4 - 1] = 0xff112233;
    assert(stream_copy(&stream, data, sizeof source - 1, large.x * 4) == -1);
    assert(shared[0] == 0xffaabbcc && stream.state == WRITABLE);
    assert(stream_copy(&stream, data, sizeof source, large.x * 4) == 0);
    assert(!memcmp(shared, source, sizeof source));
    assert(stream_send(&stream, pair[0]) == 1);
    assert(lantern_recv(pair[1], &msg) == 1 && msg.type == L_FRAME);
    assert(msg.x == large.x && msg.y == large.y && msg.value == 3);
    assert(stream_ack(&stream) == 0);
    /* Saving is a second producer on the same viewport. Never steal a
     * frame, permit writes before ACK or report a partial response. */
    const uint8_t document[] = {'A',0,255,'Z'};
    assert(stream_document(&stream,pair[0],DOC_HTML,NULL,0) == 1);
    assert(lantern_recv(pair[1],&msg) == 1 && msg.type == L_DOCUMENT);
    assert(msg.value == DOC_MISSING && stream.state == WRITABLE);
    assert(stream_document(&stream,pair[0],DOC_BINARY,document,L_CAPACITY+1) == 1);
    assert(lantern_recv(pair[1],&msg) == 1 && msg.value == DOC_TOO_LARGE);
    assert(!memcmp(shared,source,sizeof source));
    stream_reset(&stream);
    assert(!stream_copy(&stream,data,sizeof source,large.x*4));
    assert(!stream_document(&stream,pair[0],DOC_PNG,document,sizeof document));
    assert(stream_send(&stream,pair[0]) == 1);
    assert(lantern_recv(pair[1],&msg) == 1 && msg.type == L_FRAME);
    assert(!stream_document(&stream,pair[0],DOC_PNG,document,sizeof document));
    assert(!memcmp(shared,source,sizeof source) && !stream_ack(&stream));
    assert(stream_document(&stream,pair[0],DOC_PNG,document,sizeof document) == 1);
    assert(lantern_recv(pair[1],&msg) == 1 && msg.type == L_DOCUMENT &&
           msg.value == sizeof document && msg.x == DOC_PNG);
    assert(stream_copy(&stream,data,sizeof source,large.x*4) < 0);
    assert(!memcmp(shared,document,sizeof document));
    assert(!stream_ack(&stream) && stream.first);
    assert(!stream_copy(&stream,data,sizeof source,large.x*4));
    assert(!memcmp(shared,source,sizeof source) && stream.state == QUEUED);
    close(pair[0]);
    close(pair[1]);
    puts("Lantern interactive frame ownership passed");
    return 0;
}
