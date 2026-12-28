#ifndef STORY_WIRE_H
#define STORY_WIRE_H

#include <stddef.h>
#include <stdint.h>

/* Local AF_UNIX stream. All integers are little-endian on LoricaOS.
 * Request: [steps, byte count] then UTF-8 without a terminator. [0,0] resets.
 * Reply: a sequence of length-prefixed raw token pieces. Zero ends a reply,
 * negative errno ends a rejected request. A piece may split a UTF-8 scalar. */
#define STORY_SOCKET "/run/story.sock"
enum { STORY_MAX_PROMPT = 16384, STORY_PIECE = 128 };
int story_socket(const char *path, int listener);
int story_send(int fd, const char *prompt, uint32_t steps);
int story_receive(int fd, char piece[STORY_PIECE]);
int story_read(int fd, void *data, size_t len);
int story_write(int fd, const void *data, size_t len);

#endif
