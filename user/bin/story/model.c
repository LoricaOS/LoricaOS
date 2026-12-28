#define _POSIX_C_SOURCE 200809L
#include "model.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

struct story_file {
    lt_model model;
    _Alignas(float) unsigned char bytes[];
};

int story_load(lt_model **out, const char *path)
{
    *out = NULL;
    FILE *file = fopen(path, "rb");
    if (!file)
        return errno;
    struct stat sb;
    struct story_file *view = NULL;
    int err = 0;
    if (fstat(fileno(file), &sb) < 0) {
        err = errno;
    } else if (!S_ISREG(sb.st_mode) || sb.st_size <= 0 || sb.st_size > (1LL << 30)) {
        /* The file and the aligned device tiles have separate size limits. */
        err = EINVAL;
    } else {
        size_t n = (size_t)sb.st_size;
        view = malloc(sizeof(*view) + n);
        if (!view)
            err = ENOMEM;
        else if (fread(view->bytes, 1, n, file) != n)
            err = EIO;
        else
            err = lt_parse(&view->model, view->bytes, n);
    }
    fclose(file);
    if (err)
        free(view);
    else
        *out = &view->model;
    return err;
}

void story_free(lt_model *model)
{
    free(model);
}
