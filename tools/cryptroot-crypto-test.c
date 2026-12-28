#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../user/lib/libinstall/cryptroot_crypto.h"

static int matches_hex(const uint8_t *bytes, const char *expected, size_t count)
{
    static const char hex[] = "0123456789abcdef";
    if (strlen(expected) != count * 2)
        return 0;
    for (size_t i = 0; i < count; i++)
        if (hex[bytes[i] >> 4] != expected[2 * i] ||
            hex[bytes[i] & 15] != expected[2 * i + 1])
            return 0;
    return 1;
}

int main(void)
{
    uint8_t key[64], salt[16] = "salt";
    install_pbkdf2((const uint8_t *)"password", 8, salt, 1, key);
    if (!matches_hex(key, "3267a06614b9d090bc3e684eebdb6af8ee753cf80b7f7f7cf5e676c65422d054", 32))
        return 1;

    static const char plaintext[] = "0123456789abcdef0123456789abcdef";
    uint8_t data[sizeof(plaintext) - 1];
    memcpy(data, plaintext, sizeof(data));
    for (size_t i = 0; i < sizeof(key); i++)
        key[i] = (uint8_t)i;
    install_xts_ctx_t ctx;
    install_xts_init(&ctx, key);
    install_xts(&ctx, data, sizeof(data), 5, 1);
    if (!matches_hex(data, "a8f5c3ecbc0111003e7cdb3b0678bb8844f42eee4a7ec348da7d35ac4a75fef5", sizeof(data)))
        return 2;
    install_xts(&ctx, data, sizeof(data), 5, 0);
    if (memcmp(data, plaintext, sizeof(data)))
        return 3;

    puts("cryptroot-crypto: PASS (PBKDF2 and AES-256-XTS vectors)");
    return 0;
}
