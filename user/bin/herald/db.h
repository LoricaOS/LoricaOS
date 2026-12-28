#ifndef HERALD_DB_H
#define HERALD_DB_H
#include <stddef.h>

/* Package metadata authorizes system writes; uid ownership is not authority. */
#define HERALD_DB_DIR  "/etc/aegis/herald"
#define HERALD_DB_PATH HERALD_DB_DIR "/db"

typedef struct {
    char id[64];
    char version[32];
    char exec[64];
    char sha256[65];   /* 64 hex chars + NUL */
} herald_db_entry_t;

typedef struct {
    herald_db_entry_t *entries;
    size_t count, capacity;
} herald_db_t;

/* Load the entire database. Missing file => empty. On success the caller
 * frees db->entries. Returns 0 on success, negative on error. */
int db_read(herald_db_t *db);

/* Insert or replace (matched by id). Creates HERALD_DB_DIR if needed.
 * Returns 0 on success, negative on error. */
int db_put(const herald_db_entry_t *e);

/* Remove entry by id. Returns 0 if removed, 1 if not present, negative error. */
int db_remove(const char *id);

/* Find by id: 1 found (fills *out), 0 not found, negative error. */
int db_find(const char *id, herald_db_entry_t *out);

/* Direct database I/O at a transaction-staged copy, or NULL for the default.
 * An overlong path returns -1 and leaves the previous selection unchanged. */
int db_set_path(const char *path);
#endif
