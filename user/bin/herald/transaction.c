#include "transaction.h"
#include "dirs.h"
#include "../../lib/aegis_sync.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TXN_BACKUP  HERALD_TXN_DIR "/backup"
#define TXN_STATE   HERALD_TXN_DIR "/state"
#define TXN_JOURNAL HERALD_TXN_DIR "/journal"
#define TXN_DELETE  HERALD_TXN_DIR "/delete"
#define TXN_PATH_MAX HERALD_PATH_MAX

static int safe_rel(const char *path)
{
    const char *p;
    if (!path || !path[0] || path[0] == '/' || strpbrk(path, "\r\n")) return 0;
    for (p = path; *p;) {
        const char *e = strchr(p, '/');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n == 0 || (n == 1 && p[0] == '.') ||
            (n == 2 && p[0] == '.' && p[1] == '.')) return 0;
        if (!e) break;
        p = e + 1;
    }
    return 1;
}

int txn_stage_path(char *out, size_t size, const char *path)
{
    if (!out || !safe_rel(path) ||
        snprintf(out, size, "%s/%s", HERALD_TXN_STAGE, path) >= (int)size)
        return -1;
    return 0;
}

static int copy_file(const char *src, const char *dst)
{
    /* Keep the old inode intact until the copy, mode and close all succeed.
     * A crash leaves the scratch file inside the protected transaction. */
    char tmp[] = HERALD_TXN_DIR "/copy.XXXXXX";
    char buf[16384];
    struct stat st;
    int in = open(src, O_RDONLY | O_NOFOLLOW), out = -1, rc = -1;
    if (in < 0 || fstat(in, &st) != 0 || !S_ISREG(st.st_mode) ||
        mkdir_parents(dst) != 0) goto done;
    out = mkstemp(tmp);
    if (out < 0) goto done;
    off_t left = st.st_size;
    for (;;) {
        ssize_t n = read(in, buf, sizeof(buf)), off = 0;
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || n > left) goto done;
        if (n == 0) break;
        left -= n;
        while (off < n) {
            ssize_t w = write(out, buf + off, (size_t)(n - off));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) goto done;
            off += w;
        }
    }
    if (left || fchmod(out, st.st_mode & 0777) != 0 || fsync(out) != 0) goto done;
    rc = 0;
done:
    if (in >= 0 && close(in) != 0) rc = -1;
    if (out < 0) return -1;
    if (close(out) == 0 && rc == 0 && rename(tmp, dst) == 0) return 0;
    unlink(tmp);
    return -1;
}

static int remove_tree(const char *path)
{
    DIR *d = opendir(path);
    struct dirent *de;
    if (!d) return errno == ENOENT ? 0 : -1;
    for (;;) {
        char child[TXN_PATH_MAX];
        struct stat st;
        errno = 0;
        de = readdir(d);
        if (!de) {
            int failed = errno != 0;
            if (closedir(d) != 0 || failed) return -1;
            break;
        }
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (snprintf(child, sizeof(child), "%s/%s", path, de->d_name) >=
            (int)sizeof(child) || lstat(child, &st) != 0) {
            closedir(d); return -1;
        }
        if (S_ISDIR(st.st_mode)) {
            if (remove_tree(child) != 0) { closedir(d); return -1; }
        } else if (unlink(child) != 0) { closedir(d); return -1; }
    }
    return rmdir(path) == 0 || errno == ENOENT ? 0 : -1;
}

static int replace_state(const char *state)
{
    char tmp[] = TXN_STATE ".tmp";
    int fd, failed;
    if (mkdir_p(HERALD_TXN_DIR) != 0) return -1;
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    failed = write(fd, state, strlen(state)) != (ssize_t)strlen(state) ||
             write(fd, "\n", 1) != 1 || fsync(fd) != 0;
    if (close(fd) != 0) failed = 1;
    if (failed) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, TXN_STATE) != 0) { unlink(tmp); return -1; }
    return 0;
}

static int write_state(const char *state)
{
    return replace_state(state) == 0 && aegis_sync() == 0 ? 0 : -1;
}

static int journal(int fd, char op, const char *path)
{
    char line[TXN_PATH_MAX + 4];
    int n = snprintf(line, sizeof(line), "%c\t%s\n", op, path);
    return n > 0 && n < (int)sizeof(line) && write(fd, line, (size_t)n) == n &&
           fsync(fd) == 0 ? 0 : -1;
}

static int prepare_target(int jfd, const char *rel)
{
    char dst[TXN_PATH_MAX], bak[TXN_PATH_MAX];
    struct stat st;
    if (!safe_rel(rel) || snprintf(dst, sizeof(dst), "/%s", rel) >= (int)sizeof(dst) ||
        snprintf(bak, sizeof(bak), "%s/%s", TXN_BACKUP, rel) >= (int)sizeof(bak) ||
        mkdir_parents(dst) != 0)
        return -1;
    if (lstat(dst, &st) == 0) {
        if (!S_ISREG(st.st_mode) || copy_file(dst, bak) != 0 || journal(jfd, 'R', rel) != 0)
            return -1;
    } else if (errno == ENOENT) {
        if (journal(jfd, 'N', rel) != 0) return -1;
    } else return -1;
    return 0;
}

static int apply_delete(int jfd, const char *rel)
{
    char dst[TXN_PATH_MAX];
    struct stat st;
    if (!safe_rel(rel) || snprintf(dst, sizeof(dst), "/%s", rel) >= (int)sizeof(dst))
        return -1;
    if (lstat(dst, &st) != 0) return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(st.st_mode) || prepare_target(jfd, rel) != 0) return -1;
    return unlink(dst);
}

static int apply_stage_dir(int jfd, const char *dir, const char *relbase)
{
    DIR *d = opendir(dir);
    struct dirent *de;
    if (!d) return -1;
    for (;;) {
        char src[TXN_PATH_MAX], rel[TXN_PATH_MAX], dst[TXN_PATH_MAX];
        struct stat st;
        errno = 0;
        de = readdir(d);
        if (!de) {
            int failed = errno != 0;
            return closedir(d) == 0 && !failed ? 0 : -1;
        }
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (snprintf(src, sizeof(src), "%s/%s", dir, de->d_name) >= (int)sizeof(src) ||
            snprintf(rel, sizeof(rel), "%s%s%s", relbase,
                     relbase[0] ? "/" : "", de->d_name) >= (int)sizeof(rel) ||
            lstat(src, &st) != 0) { closedir(d); return -1; }
        if (S_ISDIR(st.st_mode)) {
            if (apply_stage_dir(jfd, src, rel) != 0) { closedir(d); return -1; }
            continue;
        }
        if (!S_ISREG(st.st_mode) || prepare_target(jfd, rel) != 0 ||
            snprintf(dst, sizeof(dst), "/%s", rel) >= (int)sizeof(dst) ||
            rename(src, dst) != 0) { closedir(d); return -1; }
    }
}

/* Journal and ownership records are newline-terminated. A partial record
 * must never be interpreted as a shorter path or a successful end of file. */
static int read_record(FILE *f, char *line, size_t size)
{
    if (!fgets(line, size, f)) return ferror(f) ? -1 : 0;
    char *nl = strchr(line, '\n');
    if (!nl) return -1;
    if (nl > line && nl[-1] == '\r') nl--;
    *nl = '\0';
    return 1;
}

static int rollback(void)
{
    FILE *f = fopen(TXN_JOURNAL, "r");
    char line[TXN_PATH_MAX + 4];
    int rc;
    if (!f) return -1;
    while ((rc = read_record(f, line, sizeof(line))) > 0) {
        char *rel = line + 2;
        char dst[TXN_PATH_MAX], bak[TXN_PATH_MAX];
        if ((line[0] != 'R' && line[0] != 'N') || line[1] != '\t' || !safe_rel(rel) ||
            snprintf(dst, sizeof(dst), "/%s", rel) >= (int)sizeof(dst)) {
            fclose(f); return -1;
        }
        if (line[0] == 'N') {
            if (unlink(dst) != 0 && errno != ENOENT) { fclose(f); return -1; }
        } else {
            if (snprintf(bak, sizeof(bak), "%s/%s", TXN_BACKUP, rel) >= (int)sizeof(bak) ||
                copy_file(bak, dst) != 0) {
                fclose(f); return -1;
            }
        }
    }
    if (fclose(f) != 0 || rc < 0) return -1;
    return aegis_sync() == 0 ? 0 : -1;
}

static int clear_pending(void)
{
    if (unlink(HERALD_UPDATE_PENDING) != 0 && errno != ENOENT) return -1;
    return aegis_sync() == 0 ? 0 : -1;
}

int txn_recover(void)
{
    FILE *f = fopen(TXN_STATE, "r");
    char state[32] = "";
    int rc = 0;
    if (!f) return errno == ENOENT ? 0 : -1;
    int got = read_record(f, state, sizeof(state));
    if (fclose(f) != 0 || got != 1) return -1;
    if (!strcmp(state, "pending-kernel"))
        return 1;
    if (!strcmp(state, "applying")) {
        if (rollback() != 0) rc = -1;
    } else if (!strcmp(state, "committed")) {
        if (clear_pending() != 0) rc = -1;
    } else if (strcmp(state, "prepared")) {
        return -1;
    }
    if (rc == 0 && remove_tree(HERALD_TXN_DIR) != 0) rc = -1;
    return rc;
}

int txn_finalize(void)
{
    FILE *f = fopen(TXN_STATE, "r");
    char state[32] = "";
    if (!f) return -1;
    int got = read_record(f, state, sizeof(state));
    if (fclose(f) != 0 || got != 1 || strcmp(state, "pending-kernel")) return -1;
    if (write_state("committed") != 0 || clear_pending() != 0) return -1;
    return remove_tree(HERALD_TXN_DIR);
}

int txn_rollback(void)
{
    if (rollback() != 0) return -1;
    return remove_tree(HERALD_TXN_DIR);
}

static int create_empty(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    int failed = fsync(fd) != 0;
    return close(fd) == 0 && !failed ? 0 : -1;
}

int txn_begin(void)
{
    if (txn_recover() != 0 || mkdir_p(HERALD_TXN_STAGE) != 0 ||
        mkdir_p(TXN_BACKUP) != 0 || write_state("prepared") != 0 ||
        create_empty(TXN_JOURNAL) != 0 || create_empty(TXN_DELETE) != 0)
        return -1;
    return txn_stage_existing(&HERALD_DB_PATH[1]);
}

int txn_abort(void)
{
    return txn_recover();
}

int txn_stage_existing(const char *path)
{
    char src[TXN_PATH_MAX], dst[TXN_PATH_MAX];
    struct stat st;
    if (!safe_rel(path) || snprintf(src, sizeof(src), "/%s", path) >= (int)sizeof(src) ||
        txn_stage_path(dst, sizeof(dst), path) != 0) return -1;
    if (lstat(src, &st) != 0) return errno == ENOENT ? mkdir_parents(dst) : -1;
    return S_ISREG(st.st_mode) ? copy_file(src, dst) : -1;
}

int txn_owner_open(const char *id)
{
    char rel[160], path[TXN_PATH_MAX];
    if (!id || !id[0] || strchr(id, '/') ||
        snprintf(rel, sizeof(rel), HERALD_DB_DIR "/owners/%s.list", id) >= (int)sizeof(rel) ||
        txn_stage_path(path, sizeof(path), rel + 1) != 0 || mkdir_parents(path) != 0)
        return -1;
    return open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
}

int txn_owner_add(int fd, const char *path)
{
    size_t n;
    if (fd < 0 || !safe_rel(path) || (n = strlen(path)) >= TXN_PATH_MAX) return -1;
    return write(fd, path, n) == (ssize_t)n && write(fd, "\n", 1) == 1 ? 0 : -1;
}

static int listed(FILE *f, const char *path)
{
    char line[TXN_PATH_MAX + 1];
    int rc;
    if (fseek(f, 0, SEEK_SET) != 0) return -1;
    while ((rc = read_record(f, line, sizeof(line))) > 0) {
        if (!strcmp(line, path)) return 1;
    }
    return rc;
}

static int queue_delete(const char *path)
{
    int fd;
    size_t n;
    if (!safe_rel(path)) return -1;
    fd = open(TXN_DELETE, O_WRONLY | O_APPEND);
    if (fd < 0) return -1;
    n = strlen(path);
    if (write(fd, path, n) != (ssize_t)n || write(fd, "\n", 1) != 1 || fsync(fd) != 0) {
        close(fd); return -1;
    }
    return close(fd);
}

int txn_remove_stale(const char *id, const char *new_owner_path)
{
    char old[TXN_PATH_MAX], line[TXN_PATH_MAX + 1];
    FILE *of, *nf;
    int rc;
    if (!id || strchr(id, '/') || snprintf(old, sizeof(old),
        HERALD_DB_DIR "/owners/%s.list", id) >= (int)sizeof(old)) return -1;
    of = fopen(old, "r");
    if (!of) return errno == ENOENT ? 0 : -1;
    nf = fopen(new_owner_path, "r");
    if (!nf) { fclose(of); return -1; }
    while ((rc = read_record(of, line, sizeof(line))) > 0) {
        if (!line[0]) continue;
        int keep = listed(nf, line);
        if (keep < 0 || (!keep && queue_delete(line) != 0)) {
            rc = -1;
            break;
        }
    }
    if (fclose(nf) != 0) rc = -1;
    if (fclose(of) != 0) rc = -1;
    return rc;
}

int txn_remove_owned(const char *id)
{
    char old[TXN_PATH_MAX], line[TXN_PATH_MAX + 1];
    FILE *f;
    struct stat st;
    int rc;
    if (!id || strchr(id, '/') || snprintf(old, sizeof(old),
        HERALD_DB_DIR "/owners/%s.list", id) >= (int)sizeof(old)) return -1;
    /* ponytail: packages own files, not directories; empty directories may
     * remain after removal. Track directory ownership only if that matters. */
    if (lstat(old, &st) != 0) return errno == ENOENT ? 1 : -1;
    if (!S_ISREG(st.st_mode)) return -1;
    f = fopen(old, "r");
    if (!f) return -1;
    while ((rc = read_record(f, line, sizeof(line))) > 0) {
        if (line[0] && queue_delete(line) != 0) { fclose(f); return -1; }
    }
    if (fclose(f) != 0 || rc < 0) return -1;
    if (old[0] == '/') return queue_delete(old + 1);
    return -1;
}

/* Pre-ownership bundles have three known files. Journal them alongside
 * the database so that even a late policy or DB error restores the app. */
int txn_remove_legacy(const herald_db_entry_t *entry)
{
    char path[256];
    snprintf(path, sizeof(path), "apps/%s/%s", entry->id, entry->exec);
    if (queue_delete(path) != 0) return -1;
    snprintf(path, sizeof(path), "apps/%s/app.ini", entry->id);
    if (queue_delete(path) != 0) return -1;
    snprintf(path, sizeof(path), "etc/aegis/caps.d/%s", entry->exec);
    return queue_delete(path);
}

int txn_commit(void)
{
    FILE *df;
    char line[TXN_PATH_MAX + 1];
    int jfd, got, rc = -1;
    struct stat st;
    int pending = lstat(HERALD_TXN_STAGE HERALD_UPDATE_PENDING, &st) == 0;
    if (!pending && errno != ENOENT) return -1;
    if (write_state("applying") != 0) return -1;
    jfd = open(TXN_JOURNAL, O_WRONLY | O_APPEND);
    if (jfd < 0) return -1;
    df = fopen(TXN_DELETE, "r");
    if (!df) goto done;
    while ((got = read_record(df, line, sizeof(line))) > 0) {
        if (line[0] && apply_delete(jfd, line) != 0) { fclose(df); goto done; }
    }
    if (fclose(df) != 0 || got < 0) goto done;
    if (apply_stage_dir(jfd, HERALD_TXN_STAGE, "") != 0) goto done;
    if (close(jfd) != 0) { jfd = -1; goto done; }
    jfd = -1;
    if (aegis_sync() != 0 ||
        replace_state(pending ? "pending-kernel" : "committed") != 0) goto done;
    if (aegis_sync() != 0) {
        /* The rename is visible. Never start restoring files while recovery
         * could still interpret the transaction as a completed update. */
        if (write_state("applying") != 0) return -1;
        goto done;
    }
    rc = 0;
done:
    if (jfd >= 0) close(jfd);
    if (rc != 0) {
        rollback();
        return -1;
    }
    /* Kernel updates retain rollback data until lorica-update verifies the ESP. */
    if (!pending && remove_tree(HERALD_TXN_DIR) != 0)
        fprintf(stderr, "herald: warning: committed update but failed to clean transaction files\n");
    return 0;
}
