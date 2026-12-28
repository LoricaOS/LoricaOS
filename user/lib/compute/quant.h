#ifndef LORICA_COMPUTE_QUANT_H
#define LORICA_COMPUTE_QUANT_H

#include <stdint.h>

static inline uint16_t scale_bits(const uint8_t *p)
{
    return p[0] | ((uint16_t)p[1] << 8);
}

static inline float lc_block_scale(const uint8_t *p)
{
    uint16_t h = scale_bits(p);
    unsigned exponent = (h >> 10) & 31;
    unsigned fraction = h & 1023;
    if (!exponent)
        return (h & 0x8000 ? -0x1p-24f : 0x1p-24f) * fraction;
    uint32_t bits = ((uint32_t)(h & 0x8000) << 16) |
                    ((exponent == 31 ? 255 : exponent + 112) << 23) | (fraction << 13);
    float result;
    __builtin_memcpy(&result, &bits, sizeof(result));
    return result;
}

#endif
