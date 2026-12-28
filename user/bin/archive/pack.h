#ifndef LORICA_PACK_H
#define LORICA_PACK_H
#include <stdint.h>
typedef struct {
    int (*item)(const char *name, int folder, int64_t bytes);
    int (*tick)(const char *name, unsigned files, uint64_t done);
    unsigned files;
    uint64_t done;
    char error[256];
} pack_t;

int pack_write(pack_t *, const char *fmt, const char *path, char **files);
int pack_read(pack_t *, const char *path, const char *dest, const char *only, int flatten);
#endif
