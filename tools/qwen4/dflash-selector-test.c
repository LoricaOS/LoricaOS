/* Standalone greedy selector tests. No model weights or GGML required. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include "dflash-selector.h"

static void test_walk(void)
{
    /* Row zero and padding are deliberately unusable. The winning column
     * changes twice and is unrelated to the selected vocabulary ID. */
    float rows[][13] = {
        {NAN},
        {11, 12, 13, -9, -3, 0, 4, 0, 0, 1, 0, 0, NAN},
        {21, 22, 23,  5,  0, 0, 0, 0, 4, 0, 9, 0, NAN},
        {31, 32, 33,  0,  3, 0, 8, 8, 3, 0, 0, 5, NAN},
    };
    int32_t out[4] = {-1,-1,-1,-1};
    assert(dflash_select(*rows, 13, 3, 34, 0, 0, out) == 0 && out[0] == -1);
    assert(dflash_select(*rows, 13, 3, 34, 3, 0.90f, out) == 2);
    assert(out[0] == 13 && out[1] == 22 && out[2] == -1);
    assert(dflash_select(*rows, 13, 3, 34, 3, 0, out) == 3);
    assert(out[2] == 31 && out[3] == -1); /* tie favors the first candidate */
    rows[1][3] = 10001;
    rows[1][4] = 10000;
    rows[1][5] = 10000;
    assert(dflash_select(*rows, 13, 3, 34, 3, 0.58f, out) == 0);
    assert(out[0] == 13);
    assert(dflash_select(*rows, 13, 3, 34, 2, 0.57f, out) == 2);
    assert(out[0] == 11 && out[1] == 21 && out[2] == 31);
}

static void test_invalid(void)
{
    float rows[][6] = {{0}, {0,1,0,1,0,0}, {3,4,0,0,0,1}};
    int32_t out[2] = {-1,-1};
    assert(dflash_select(NULL, 6, 2, 5, 2, 0, out) < 0);
    assert(dflash_select(*rows, 6, 2, 5, 2, 0, NULL) < 0);
    assert(dflash_select(*rows, 5, 2, 5, 2, 0, out) < 0);
    assert(dflash_select(*rows, -1, 2, 5, 2, 0, out) < 0);
    assert(dflash_select(*rows, 6, 0, 5, 2, 0, out) < 0);
    assert(dflash_select(*rows, 6, 2, 1, 2, 0, out) < 0);
    assert(dflash_select(*rows, INT_MAX, 65536, 65536, 2, 0, out) < 0);
    assert(dflash_select(*rows, 6, 2, 5, -1, 0, out) < 0);
    assert(dflash_select(*rows, 6, 2, 5, 9, 0, out) < 0);
    assert(dflash_select(*rows, 6, 2, 5, 2, NAN, out) < 0);
    assert(dflash_select(*rows, 6, 2, 5, 2, -0.1f, out) < 0);
    assert(dflash_select(*rows, 6, 2, 5, 2, 1.1f, out) < 0);
    float invalid[] = {-1, 5, 3.5f, INFINITY, -INFINITY, NAN};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        rows[2][1] = invalid[i];
        assert(dflash_select(*rows, 6, 2, 5, 2, 0, out) < 0);
        assert(out[0] == -1 && out[1] == -1);
    }
    rows[2][1] = 4;
    rows[2][4] = NAN;
    assert(dflash_select(*rows, 6, 2, 5, 2, 0, out) < 0);
    rows[2][4] = INFINITY;
    assert(dflash_select(*rows, 6, 2, 5, 2, 0, out) < 0);
    assert(out[0] == -1 && out[1] == -1);
    rows[2][4] = 1;
    assert(dflash_select(*rows, 6, 2, 5, 2, 0.5f, out) == 2);
    assert(out[0] == 1 && out[1] == 3);
}

static void test_full_block(void)
{
    float rows[9][2048] = {0};
    int32_t out[8];
    for (int i = 1; i <= 8; ++i) {
        for (int c = 0; c < 16; ++c)
            rows[i][c] = 248304 + c;
        for (int predecessor = 0; predecessor < 16; ++predecessor)
            rows[i][16 + 16*predecessor + (predecessor + 15)%16] = 40;
    }
    assert(dflash_select(*rows, 2048, 16, 248320, 8, 0.99f, out) == 8);
    for (int i = 0; i < 8; ++i)
        assert(out[i] == 248319 - i);
}

int main(void)
{
    test_walk();
    test_invalid();
    test_full_block();
    puts("PASS DFlash2 predecessor walk, confidence, padding and malformed rows");
    return 0;
}
