/* Compile the pinned upstream implementation for long mode as well.
 * Only complete, non-final blocks arrive here. The BIOS stream filter
 * retains the final block, handles padding and checks the full digest. */
#include <crypt/blake2b.c>

__attribute__((section(".entry")))
void hash_blocks(struct blake2b_state *state, const uint8_t *input, uint32_t bytes) {
    while (bytes) {
        blake2b_increment_counter(state, BLAKE2B_BLOCK_BYTES);
        blake2b_compress(state, input);
        input += BLAKE2B_BLOCK_BYTES;
        bytes -= BLAKE2B_BLOCK_BYTES;
    }
}
