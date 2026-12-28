/* Host regression test for the same pack.c used by /bin/archive. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#undef NDEBUG
#include "pack.h"
#include <archive.h>
#include <assert.h>
#include <errno.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static unsigned char binary[65537];
static const char first[] = "one\n", note[] = "keep this\n";
static const char nested[] = "line 1\nline 2\n";
static unsigned listed;

static void put(const char *path, const void *data, size_t n)
{
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(data, 1, n, f) == n && !fclose(f));
}

static void check(const char *path, const void *data, size_t n)
{
    unsigned char buf[sizeof(binary)];
    FILE *f = fopen(path, "rb");
    assert(f && n <= sizeof(buf));
    assert(fread(buf, 1, n, f) == n && !memcmp(buf, data, n));
    assert(fgetc(f) == EOF && feof(f) && !ferror(f) && !fclose(f));
}

static void absent(const char *path)
{
    struct stat st;
    assert(lstat(path, &st) == -1 && errno == ENOENT);
}

static int listing(const char *name, int folder, int64_t bytes)
{
    static const struct { const char *name; int folder; int64_t size; } expected[] = {
        {"first.txt", 0, sizeof(first)-1}, {"data.bin", 0, sizeof(binary)},
        {"docs", 1, 0}, {"docs/a b", 1, 0}, {"docs/a b/empty", 1, 0},
        {"docs/a b/story.txt", 0, sizeof(nested)-1}, {"docs/zero", 0, 0},
    };
    for (unsigned i = 0; i < sizeof(expected)/sizeof(*expected); ++i) {
        if (strcmp(expected[i].name, name)) continue;
        assert(!(listed & (1u << i)));
        assert(folder == expected[i].folder && bytes == expected[i].size);
        listed |= 1u << i;
        return 0;
    }
    fprintf(stderr, "Unexpected member %s\n", name);
    return -1;
}

static int cancel_mid_file(const char *name, unsigned files, uint64_t bytes)
{
    /* Stop after a chunk has actually crossed the archive boundary. */
    return !strcmp(name, "data.bin") && files == 1 && bytes > sizeof(first)-1;
}

static void cancelled(const pack_t *p)
{
    assert(strstr(p->error, "Cancelled") && p->files == 1);
    assert(p->done > sizeof(first)-1 && p->done < sizeof(first)-1 + sizeof(binary));
}

/* Verify the requested container and compressor independently of pack_read,
 * which auto-detects both formats. */
static void check_format(const char *path, int zip)
{
    struct archive *a = archive_read_new();
    assert(a);
    assert(!(zip ? archive_read_support_format_zip(a) : archive_read_support_format_tar(a)));
    if (!zip) assert(!archive_read_support_filter_gzip(a));
    assert(!archive_read_open_filename(a, path, 16384));
    struct archive_entry *e;
    assert(!archive_read_next_header(a, &e));
    assert((archive_format(a) & ARCHIVE_FORMAT_BASE_MASK) ==
           (zip ? ARCHIVE_FORMAT_ZIP : ARCHIVE_FORMAT_TAR));
    assert(archive_filter_code(a, 0) == (zip ? ARCHIVE_FILTER_NONE : ARCHIVE_FILTER_GZIP));
    assert(!archive_read_free(a));
}

static void exercise(const char *format, const char *path)
{
    assert(!mkdir(format, 0700) && !chdir(format));
    assert(!mkdir("docs", 0700) && !mkdir("docs/a b", 0700));
    assert(!mkdir("docs/a b/empty", 0700));
    put("docs/a b/story.txt", nested, sizeof(nested)-1);
    put("docs/zero", "", 0);
    put("first.txt", first, sizeof(first)-1);
    put("data.bin", binary, sizeof(binary));
    char *sources[] = {"first.txt", "data.bin", "docs", NULL};
    const size_t bytes = sizeof(first)-1 + sizeof(binary) + sizeof(nested)-1;

    pack_t p = {.tick=cancel_mid_file};
    assert(pack_write(&p, format, path, sources) < 0);
    cancelled(&p);
    absent(path);

    p = (pack_t){0};
    assert(!pack_write(&p, format, path, sources));
    assert(!p.error[0] && p.files == 4 && p.done == bytes);
    check_format(path, !strcmp(format, "zip"));

    listed = 0;
    p = (pack_t){.item=listing};
    assert(!pack_read(&p, path, NULL, NULL, 0) && listed == 0x7f);
    p = (pack_t){0};
    assert(!pack_read(&p, path, "restored", NULL, 0));
    assert(!p.error[0] && p.files == 4 && p.done == bytes);
    check("restored/first.txt", first, sizeof(first)-1);
    check("restored/data.bin", binary, sizeof(binary));
    check("restored/docs/a b/story.txt", nested, sizeof(nested)-1);
    check("restored/docs/zero", "", 0);
    assert(!rmdir("restored/docs/a b/empty"));

    p = (pack_t){0};
    assert(!pack_read(&p, path, "dragged", "docs/a b/story.txt", 1));
    assert(p.files == 1 && p.done == sizeof(nested)-1);
    check("dragged/story.txt", nested, sizeof(nested)-1);
    absent("dragged/docs");
    absent("dragged/first.txt");

    put("occupied", note, sizeof(note)-1);
    p = (pack_t){0};
    assert(pack_write(&p, format, "occupied", sources) < 0 && p.error[0]);
    check("occupied", note, sizeof(note)-1);

    assert(!mkdir("existing", 0700));
    put("existing/first.txt", note, sizeof(note)-1);
    p = (pack_t){0};
    assert(pack_read(&p, path, "existing", NULL, 0) < 0 && p.error[0]);
    check("existing/first.txt", note, sizeof(note)-1);
    absent("existing/data.bin");

    char *duplicates[] = {"first.txt", "existing/first.txt", NULL};
    p = (pack_t){0};
    assert(pack_write(&p, format, "duplicate", duplicates) < 0);
    assert(strstr(p.error, "Duplicate name"));
    absent("duplicate");
    check("first.txt", first, sizeof(first)-1);
    check("existing/first.txt", note, sizeof(note)-1);

    p = (pack_t){.tick=cancel_mid_file};
    assert(pack_read(&p, path, "partial", NULL, 0) < 0);
    cancelled(&p);
    check("partial/first.txt", first, sizeof(first)-1);
    absent("partial/data.bin");
    absent("partial/docs");
    assert(!chdir(".."));
    printf("PASS %s round trip, listing, single file, collisions, duplicate and cancellation\n", format);
}

static int cleanup(const char *path, const struct stat *st, int type, struct FTW *info)
{
    (void)st; (void)type; (void)info;
    return remove(path);
}

int main(void)
{
    char tmp[] = "archive-test.XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp));
    for (size_t i = 0; i < sizeof(binary); ++i) binary[i] = (unsigned char)(i + i/257);
    exercise("zip", "bundle.zip");
    exercise("tar.gz", "bundle.tar.gz");
    assert(!chdir("..") && !nftw(tmp, cleanup, 8, FTW_DEPTH | FTW_PHYS));
    return 0;
}
