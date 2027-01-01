#include <float.h>
#include <stdio.h>
#include <stdint.h>
#include "greedy.h"

static float values[248320 + 8];

static int check(float *x, int n, int expected)
{
    int got = greedy_token(x, n);
    if (got == expected)
        return 0;
    fprintf(stderr, "n=%d expected %d, got %d\n", n, expected, got);
    return 1;
}

int main(void)
{
    uint32_t seed = 39;
    if (check(NULL, 1, -1) || check(values, 0, -1) || check(values, -1, -1))
        return 1;
    for (int n = 1; n <= 259; ++n) {
        float *x = values + (n & 7);
        int best = 0;
        for (int i = 0; i < n; ++i) {
            seed = seed*1664525u + 1013904223u;
            x[i] = (float)(seed >> 27) - 40.0f;
            if (x[i] > x[best])
                best = i;
        }
        if (check(x, n, best))
            return 1;
        for (int i = 0; i < n; ++i) {
            float original = x[i];
            x[i] = FLT_MAX;
            if (check(x, n, i))
                return 1;
            x[i] = i%3 == 0 ? NAN : i%3 == 1 ? INFINITY : -INFINITY;
            if (check(x, n, -1))
                return 1;
            x[i] = original;
        }
        x[n/3] = -0.0f;
        x[n-1] = +0.0f;
        if (check(x, n, n/3))
            return 1;
    }
    values[248319] = FLT_MAX;
    if (check(values, 248320, 248319))
        return 1;
    values[169] = FLT_MAX;
    if (check(values, 248320, 169))
        return 1;
    puts("greedy: PASS");
    return 0;
}
