#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../user/lib/libinstall/cryptroot_crypto.h"

static int matches(const uint8_t *bytes, size_t n, const char *expected)
{
    static const char hex[] = "0123456789abcdef";
    if (strlen(expected) != n * 2) return 0;
    for (size_t i = 0; i < n; ++i)
        if (hex[bytes[i] >> 4] != expected[2*i] ||
            hex[bytes[i] & 15] != expected[2*i+1]) return 0;
    return 1;
}

int main(void)
{
    uint8_t key[64], salt[16] = "salt";
    const uint8_t password[] = "password";
    /* hashlib.pbkdf2_hmac("sha256", b"password", b"salt".ljust(16, b"\0"), rounds, 64).
     * Exercise both output blocks and the repeated HMAC path used by Setup. */
    install_pbkdf2(password, 8, salt, 1, key);
    if (!matches(key, sizeof(key),
        "3267a06614b9d090bc3e684eebdb6af8ee753cf80b7f7f7cf5e676c65422d054"
        "c3768ac71225a68d960ce3c695e6b0513b4802812b545751707cc550ac0d45a0")) return 1;
    install_pbkdf2(password, 8, salt, 100000, key);
    if (!matches(key, sizeof(key),
        "30b21944d0a92aff52c714d73cc8ed3e917f2fc02d6c548dbe59b09dc082449b"
        "5e4cff9fe7741b358c5009ec092071e995543d441b51c8d88c2cf0c84d9c99c4")) return 2;

    install_xts_ctx_t ctx;
    uint8_t data[32] = "0123456789abcdef0123456789abcdef";
    for (size_t i = 0; i < sizeof(key); ++i) key[i] = (uint8_t)i;
    install_xts_init(&ctx, key);
    install_xts(&ctx, data, sizeof(data), 5, 1);
    if (!matches(data, sizeof(data),
        "a8f5c3ecbc0111003e7cdb3b0678bb8844f42eee4a7ec348da7d35ac4a75fef5")) return 3;
    install_xts(&ctx, data, sizeof(data), 5, 0);
    if (memcmp(data, "0123456789abcdef0123456789abcdef", sizeof(data))) return 4;
    puts("cryptroot-crypto: PASS (PBKDF2 and AES-256-XTS vectors)");
    return 0;
}
