/* Run in a fresh temporary directory. No root, network or signing key needed. */
#undef NDEBUG /* The fixture setup and the checks must always run. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "db.h"
#include "dirs.h"
#include "tar.h"

static int absent(const char *path)
{
    struct stat st;
    return lstat(path, &st) == -1 && errno == ENOENT;
}

static int extract(const char *path, char type)
{
    static const char *const prefixes[] = { "apps/demo/", NULL };
    unsigned char archive[1024] = {0};
    const char *err;
    assert(strlen(path) < 100);
    strcpy((char *)archive, path);
    archive[156] = type;
    memcpy(archive + 257, "ustar", 5);
    if (type == '0') {
        archive[124] = '7'; /* octal file size */
        memcpy(archive + 512, "payload", 7);
    }
    return tar_extract_mem(archive, sizeof(archive), "stage", prefixes, &err);
}

/* Cross the old 256-package limit twice, update both ends, then compact.
 * Check the persisted rows independently of Herald's own reader. */
static void test_db_growth(void)
{
    herald_db_entry_t entry = {.version = "1", .exec = "demo"};
    assert(db_set_path("db/installed") == 0);
    for (int i = 0; i < 513; i++) {
        snprintf(entry.id, sizeof(entry.id), "pkg%d", i);
        assert(db_put(&entry) == 0);
    }
    assert(db_find("pkg512", &entry) == 1);
    strcpy(entry.version, "2");
    assert(db_put(&entry) == 0);
    strcpy(entry.id, "pkg0");
    assert(db_put(&entry) == 0);
    assert(db_remove("pkg1") == 0 && db_remove("pkg1") == 1);
    assert(db_remove("pkg300") == 0 && db_find("pkg300", &entry) == 0);

    FILE *f = fopen("db/installed", "r");
    assert(f);
    for (int i = 0; i < 513; i++) {
        char line[64], expected[64];
        if (i == 1 || i == 300) continue;
        snprintf(expected, sizeof(expected), "pkg%d\t%d\tdemo\t\n", i,
                 i == 0 || i == 512 ? 2 : 1);
        assert(fgets(line, sizeof(line), f) && !strcmp(line, expected));
    }
    assert(fgetc(f) == EOF && !ferror(f) && fclose(f) == 0);
}

int main(void)
{
    test_db_growth();
    struct stat st;
    char long_path[HERALD_PATH_MAX + 1];
    assert(mkdir_p(NULL) < 0 && mkdir_p("") < 0);
    assert(mkdir_p("/") == 0);
    assert(mkdir_p("a//b/") == 0 && mkdir_p("a/b") == 0);
    assert(mkdir_parents("a/b/c/file") == 0);
    assert(lstat("a/b/c", &st) == 0 && S_ISDIR(st.st_mode));
    assert(absent("a/b/c/file"));
    memset(long_path, 'x', sizeof(long_path) - 1);
    memcpy(long_path, "unused/", 7);
    long_path[sizeof(long_path) - 1] = 0;
    assert(mkdir_p(long_path) < 0 && errno == ENAMETOOLONG);
    assert(absent("unused"));

    /* A valid DB parent can exceed the old 255-byte mkdir buffer. */
    char db[400];
    herald_db_entry_t entry = {.id = "demo", .version = "1", .exec = "demo-bin"};
    herald_db_entry_t found = {0};
    snprintf(db, sizeof(db), "db/%0150d/%0150d/metadata", 1, 2);
    assert(db_set_path(db) == 0 && db_put(&entry) == 0);
    assert(db_set_path(long_path) < 0 && errno == ENAMETOOLONG);
    assert(db_find("demo", &found) == 1);
    assert(!strcmp(found.id, entry.id) && !strcmp(found.version, entry.version));
    assert(!strcmp(found.exec, entry.exec));
    assert(lstat(db, &st) == 0 && S_ISREG(st.st_mode));
    assert(mkdir_p(db) < 0 && errno == ENOTDIR);

    assert(extract("apps/demo/empty/", '5') == 0);
    assert(lstat("stage/apps/demo/empty", &st) == 0 && S_ISDIR(st.st_mode));
    assert(extract("apps/demo/sub/file", '0') == 0);
    assert(extract("apps/demo/sub/file/", '5') < 0);
    assert(extract("apps/demo/sub/file/child", '0') < 0);
    assert(extract("apps/demo/../bad", '0') < 0);
    assert(extract("apps/other/file", '0') < 0);
    assert(absent("stage/apps/bad"));
    assert(absent("stage/apps/other"));

    /* The failed extractions must also preserve the existing file. */
    assert(lstat("stage/apps/demo/sub/file", &st) == 0 && S_ISREG(st.st_mode));
    char data[8];
    FILE *f = fopen("stage/apps/demo/sub/file", "rb");
    assert(f && fread(data, 1, sizeof(data), f) == 7 && feof(f) && !ferror(f));
    assert(!memcmp(data, "payload", 7) && !fclose(f));

    assert(symlink("empty", "stage/apps/demo/link") == 0);
    assert(extract("apps/demo/link/", '5') < 0);
    assert(extract("apps/demo/link/child", '0') < 0);
    assert(db_set_path("stage/apps/demo/link/db") == 0 && db_put(&entry) < 0);
    assert(lstat("stage/apps/demo/empty", &st) == 0 && S_ISDIR(st.st_mode));
    assert(absent("stage/apps/demo/empty/child"));
    assert(absent("stage/apps/demo/empty/db"));
    puts("herald directories: path limits, DB and archive extraction PASS");
    return 0;
}
