/* db.c — herald installed-package database (see db.h).
 *
 * On-disk format: one line per package, TAB-separated:
 *     <id>\t<version>\t<exec>\t<sha256hex>\n
 *
 * db_put / db_remove rewrite the whole file atomically: write the new
 * contents to HERALD_DB_PATH ".tmp", then rename() it over HERALD_DB_PATH.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

#include "db.h"
#include "dirs.h"

static char db_path[512] = HERALD_DB_PATH;

int db_set_path(const char *path)
{
    if (!path) path = HERALD_DB_PATH;
    if (strlen(path) >= sizeof(db_path)) { errno = ENAMETOOLONG; return -1; }
    strcpy(db_path, path);
    return 0;
}

/* Parse one TAB-separated line into *e. Returns 0 on success, -1 if the line
 * is blank or malformed (wrong field count / over-long field). The line must
 * already have its trailing newline stripped. */
static int
parse_line(const char *line, herald_db_entry_t *e)
{
    if (line[0] == '\0')
        return -1;

    const char *fields[4];
    size_t lens[4];
    int nf = 0;

    const char *seg = line;
    for (;;) {
        const char *tab = strchr(seg, '\t');
        size_t seglen = tab ? (size_t)(tab - seg) : strlen(seg);
        if (nf >= 4)
            return -1;             /* too many fields */
        fields[nf] = seg;
        lens[nf] = seglen;
        nf++;
        if (!tab)
            break;
        seg = tab + 1;
    }
    if (nf != 4)
        return -1;                 /* too few fields */

    /* Reject fields that wouldn't fit (so we never truncate silently). */
    if (lens[0] >= sizeof(e->id) || lens[1] >= sizeof(e->version) ||
        lens[2] >= sizeof(e->exec) || lens[3] >= sizeof(e->sha256))
        return -1;

    memcpy(e->id, fields[0], lens[0]);      e->id[lens[0]] = '\0';
    memcpy(e->version, fields[1], lens[1]); e->version[lens[1]] = '\0';
    memcpy(e->exec, fields[2], lens[2]);    e->exec[lens[2]] = '\0';
    memcpy(e->sha256, fields[3], lens[3]);  e->sha256[lens[3]] = '\0';
    return 0;
}

/* The number of installed packages is independent of the transaction size.
 * Keep snapshots off the small user stack and grow them as needed. */
static int
append(herald_db_t *db, const herald_db_entry_t *entry)
{
    if (db->count == db->capacity) {
        if (db->capacity > SIZE_MAX / sizeof(*db->entries) / 2)
            return -1;
        size_t capacity = db->capacity ? db->capacity * 2 : 32;
        herald_db_entry_t *entries = realloc(db->entries, capacity * sizeof(*entries));
        if (!entries)
            return -1;
        db->entries = entries;
        db->capacity = capacity;
    }
    db->entries[db->count++] = *entry;
    return 0;
}

int
db_read(herald_db_t *db)
{
    if (!db)
        return -1;
    *db = (herald_db_t){0};

    FILE *f = fopen(db_path, "r");
    if (!f) {
        if (errno == ENOENT)
            return 0;
        return -1;
    }

    char line[512];
    int failed = 0;
    while (fgets(line, sizeof(line), f)) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';
        else {
            /* Line longer than our buffer: drain the rest so we resync to
             * the next line boundary, then skip this malformed record. */
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n')
                ;
            continue;
        }
        /* Tolerate a trailing CR. */
        char *cr = strchr(line, '\r');
        if (cr)
            *cr = '\0';

        herald_db_entry_t entry = {0};
        if (parse_line(line, &entry) != 0)
            continue;   /* malformed/blank lines are skipped */
        if (append(db, &entry) != 0) {
            failed = 1;
            break;
        }
    }

    /* Never return a partial database to a caller that may rewrite it. */
    if (ferror(f))
        failed = 1;
    if (fclose(f) != 0 || failed) {
        free(db->entries);
        *db = (herald_db_t){0};
        return -1;
    }
    return 0;
}

static herald_db_entry_t *
find_entry(const herald_db_t *db, const char *id)
{
    for (size_t i = 0; i < db->count; i++) {
        if (strcmp(db->entries[i].id, id) == 0)
            return &db->entries[i];
    }
    return NULL;
}

int
db_find(const char *id, herald_db_entry_t *out)
{
    herald_db_t db;
    if (!id || !out || db_read(&db) < 0)
        return -1;

    herald_db_entry_t *entry = find_entry(&db, id);
    int found = entry != NULL;
    if (found)
        *out = *entry;
    free(db.entries);
    return found;
}

/* Write beside the selected database, then atomically replace it. */
static int
db_write_all(const herald_db_entry_t *entries, size_t n)
{
    char tmp[sizeof(db_path) + 4];
    if (!strchr(db_path, '/') || mkdir_parents(db_path) != 0)
        return -1;
    snprintf(tmp, sizeof(tmp), "%s.tmp", db_path);

    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;

    for (size_t i = 0; i < n; i++) {
        if (fprintf(f, "%s\t%s\t%s\t%s\n",
                    entries[i].id, entries[i].version,
                    entries[i].exec, entries[i].sha256) < 0) {
            fclose(f);
            unlink(tmp);
            return -1;
        }
    }

    if (fflush(f) != 0) {
        fclose(f);
        unlink(tmp);
        return -1;
    }
    if (fclose(f) != 0) {
        unlink(tmp);
        return -1;
    }

    /* Atomic replace. */
    if (rename(tmp, db_path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

int
db_put(const herald_db_entry_t *e)
{
    herald_db_t db;
    if (!e || !e->id[0] || db_read(&db) < 0)
        return -1;

    herald_db_entry_t *entry = find_entry(&db, e->id);
    if (entry)
        *entry = *e;
    else if (append(&db, e) != 0) {
        free(db.entries);
        return -1;
    }

    int rc = db_write_all(db.entries, db.count);
    free(db.entries);
    return rc;
}

int
db_remove(const char *id)
{
    herald_db_t db;
    if (!id || !id[0] || db_read(&db) < 0)
        return -1;

    /* Compact out the matching id. */
    size_t out = 0;
    for (size_t i = 0; i < db.count; i++) {
        if (strcmp(db.entries[i].id, id) == 0)
            continue;
        if (out != i)
            db.entries[out] = db.entries[i];
        out++;
    }

    int rc = out == db.count ? 1 : db_write_all(db.entries, out);
    free(db.entries);
    return rc;
}
