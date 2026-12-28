/* Run production transaction/DB code inside a disposable chroot, never on /. */
#undef NDEBUG /* The fixture setup and the checks must always run. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "db.h"
#include "transaction.h"

/* Exercise the real command helpers. No Aegis syscall on the host. Simulate
 * deferred write errors only for the policy and anchor streams under test. */
static int fail_close, reloads;
static int close_stream(FILE *f)
{
    int rc = fclose(f);
    if (!fail_close) return rc;
    fail_close = 0;
    errno = ENOSPC;
    return EOF;
}
#define syscall(number) (reloads++, 0)
#define fclose close_stream
#define main herald_main
#include "main.c"
#undef main
#undef fclose
#undef syscall

/* Fail one transaction writeback at a time. Never issue Aegis syscalls on
 * the host. Real file descriptors let us check cleanup after fsync fails. */
static int fail_fsync, failed_fd, fail_sync;
static int test_fsync(int fd)
{
    if (!fail_fsync || --fail_fsync) return fsync(fd);
    failed_fd = fd;
    errno = EIO;
    return -1;
}

static long test_sync(long number)
{
    assert(number == SYS_sync);
    if (!fail_sync || --fail_sync) return 0;
    errno = EIO;
    return -1;
}

#define fsync test_fsync
#define syscall test_sync
#include "transaction.c"
#undef syscall
#undef fsync

/* A local fixture offers a current version and one upgrade past row 256.
 * Stop at planning, before any download or transaction. */
int repo_find(const char *name, herald_stanza_t *out)
{
    if (strcmp(name, "pkg298") && strcmp(name, "pkg299")) return 0;
    *out = (herald_stanza_t){0};
    strcpy(out->name, name);
    strcpy(out->version, !strcmp(name, "pkg299") ? "2" : "1");
    return 1;
}

int herald_version_gt(const char *a, const char *b)
{
    return strcmp(a, b) > 0; /* single-digit fixture versions */
}

static void test_db_commands(void)
{
    assert(db_set_path("./installed") == 0);
    FILE *db = fopen("./installed", "w");
    assert(db);
    for (int i = 0; i < 300; i++)
        assert(fprintf(db, "pkg%d\t1\tdemo\t\n", i) > 0);
    assert(fclose(db) == 0);

    FILE *list = fopen("./list", "w+");
    int saved = dup(STDOUT_FILENO);
    assert(list && saved >= 0 && fflush(stdout) == 0);
    assert(dup2(fileno(list), STDOUT_FILENO) >= 0);
    assert(cmd_list() == 0 && fflush(stdout) == 0);
    assert(dup2(saved, STDOUT_FILENO) >= 0 && close(saved) == 0);
    rewind(list);
    for (int i = 0; i < 300; i++) {
        int id, version;
        assert(fscanf(list, "pkg%d %d\n", &id, &version) == 2);
        assert(id == i && version == 1);
    }
    assert(fgetc(list) == EOF && !ferror(list) && fclose(list) == 0);

    static herald_stanza_t set[HERALD_MAX_INSTALL];
    int count = 0;
    assert(plan_upgrades(NULL, set, &count) == 0);
    assert(count == 1 && !strcmp(set[0].name, "pkg299"));
    count = 0;
    assert(plan_upgrades("pkg299", set, &count) == 0);
    assert(count == 1 && !strcmp(set[0].name, "pkg299"));
    assert(db_set_path(NULL) == 0);
}

static void dirs(const char *path)
{
    char buf[768];
    assert(strlen(path) < sizeof(buf));
    strcpy(buf, path);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        assert(mkdir(buf, 0755) == 0 || errno == EEXIST);
        *p = '/';
    }
}

static void put(const char *path, const char *bytes)
{
    dirs(path);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    assert(fd >= 0);
    assert(write(fd, bytes, strlen(bytes)) == (ssize_t)strlen(bytes));
    assert(fsync(fd) == 0);
    assert(close(fd) == 0);
}

static int equals(const char *path, const char *bytes)
{
    char buf[512];
    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size != (off_t)strlen(bytes))
        return 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, buf, sizeof(buf));
    return close(fd) == 0 && n == (ssize_t)strlen(bytes) &&
           !memcmp(buf, bytes, (size_t)n);
}

static int absent(const char *path)
{
    struct stat st;
    return lstat(path, &st) == -1 && errno == ENOENT;
}

static void demo_version(const char *version)
{
    herald_db_entry_t found = {0};
    assert(db_find("demo", &found) == 1);
    assert(!strcmp(found.id, "demo") && !strcmp(found.exec, "demo"));
    assert(!strcmp(found.version, version));
}

static void stage(const char *path, const char *bytes)
{
    char out[768];
    assert(txn_stage_path(out, sizeof(out), path) == 0);
    put(out, bytes);
}

static void pending_update(const char *payload)
{
    herald_db_entry_t next = {.id = "demo", .version = "3", .exec = "demo"};
    assert(txn_begin() == 0);
    stage("bin/demo", payload);
    stage(&HERALD_UPDATE_PENDING[1], "pending\n");
    assert(db_set_path(HERALD_TXN_STAGE HERALD_DB_PATH) == 0);
    assert(db_put(&next) == 0);
    assert(db_set_path(NULL) == 0);
    demo_version("2");
    assert(txn_commit() == 0 && txn_recover() == 1);
    assert(equals(HERALD_TXN_DIR "/state", "pending-kernel\n"));
    assert(equals(HERALD_UPDATE_PENDING, "pending\n"));
    assert(equals("/bin/demo", payload));
    demo_version("3");
}

static void test_remove(void)
{
    herald_db_entry_t entry = {.id = "legacy", .version = "1", .exec = "legacy"};
    assert(db_put(&entry) == 0);
    put("/apps/legacy/legacy", "payload");
    put("/apps/legacy/app.ini", "settings");

    /* A late failure deleting a policy must restore both earlier deletions. */
    dirs("/etc/aegis/caps.d/legacy/child");
    assert(cmd_remove("legacy") != 0 && !reloads);
    assert(equals("/apps/legacy/legacy", "payload"));
    assert(equals("/apps/legacy/app.ini", "settings"));
    assert(db_find("legacy", &entry) == 1 && absent(HERALD_TXN_DIR));
    assert(rmdir("/etc/aegis/caps.d/legacy") == 0);
    put("/etc/aegis/caps.d/legacy", "service\n");

    /* No fallback to legacy deletion on unreadable or partial ownership. */
    const char *owner = HERALD_DB_DIR "/owners/legacy.list";
    dirs(owner);
    assert(mkdir(owner, 0755) == 0);
    assert(cmd_remove("legacy") != 0 && !reloads);
    assert(rmdir(owner) == 0);
    put(owner, "apps/legacy/legacy\napps/legacy/app.ini");
    assert(cmd_remove("legacy") != 0 && !reloads);
    assert(db_find("legacy", &entry) == 1 && absent(HERALD_TXN_DIR));
    assert(equals("/apps/legacy/legacy", "payload"));
    assert(unlink(owner) == 0);

    assert(cmd_remove("legacy") == 0 && reloads == 1);
    assert(absent("/apps/legacy") && absent("/etc/aegis/caps.d/legacy"));
    assert(db_find("legacy", &entry) == 0 && absent(HERALD_TXN_DIR));
}

static void test_writeback(void)
{
    /* The journal and deletion list are fsynced after the state file. */
    for (int i = 2; i <= 3; i++) {
        fail_fsync = i;
        failed_fd = -1;
        assert(txn_begin() < 0 && failed_fd >= 0);
        assert(fcntl(failed_fd, F_GETFD) < 0 && errno == EBADF);
        assert(txn_abort() == 0 && absent(HERALD_TXN_DIR));
    }

    fail_sync = 1;
    assert(txn_begin() < 0 && !fail_sync);
    assert(txn_abort() == 0 && absent(HERALD_TXN_DIR));

    /* Fail the applying marker, the payload or the final state marker.
     * Even after rename, an unconfirmed commit must allow rollback. */
    for (int i = 1; i <= 3; i++) {
        assert(txn_begin() == 0);
        stage("bin/victim", "replacement");
        if (i == 3) stage(&HERALD_UPDATE_PENDING[1], "pending\n");
        fail_sync = i;
        assert(txn_commit() < 0 && !fail_sync);
        assert(txn_abort() == 0 && absent(HERALD_TXN_DIR));
        assert(equals("/bin/victim", "original") && absent(HERALD_UPDATE_PENDING));
    }

    /* A failed restore flush must retain the journal and backup for retry. */
    put(TXN_STATE, "applying\n");
    put(TXN_JOURNAL, "R\tbin/victim\n");
    put(TXN_BACKUP "/bin/victim", "original");
    put("/bin/victim", "replacement");
    fail_sync = 1;
    assert(txn_recover() < 0 && !fail_sync);
    assert(equals(TXN_JOURNAL, "R\tbin/victim\n"));
    assert(equals(TXN_BACKUP "/bin/victim", "original"));
    assert(txn_recover() == 0 && absent(HERALD_TXN_DIR));
    assert(equals("/bin/victim", "original"));

    /* After the kernel has been verified, retry completion rather than
     * discarding the journal when either finalization flush fails. */
    for (int i = 1; i <= 2; i++) {
        assert(txn_begin() == 0);
        stage(&HERALD_UPDATE_PENDING[1], "pending\n");
        assert(txn_commit() == 0);
        fail_sync = i;
        assert(txn_finalize() < 0 && !fail_sync);
        assert(equals(TXN_STATE, "committed\n") && !absent(TXN_JOURNAL));
        assert(absent(HERALD_UPDATE_PENDING) == (i == 2));
        fail_sync = 1;
        assert(txn_recover() < 0 && !fail_sync && !absent(TXN_JOURNAL));
        assert(txn_recover() == 0 && absent(HERALD_TXN_DIR));
        assert(absent(HERALD_UPDATE_PENDING));
    }
}

static void test_transaction_io(void)
{
    assert(transaction_begin() == 0);
    fail_close = 1;
    assert(anchor_register("lib/demo/") < 0 && !fail_close);
    assert(transaction_finish(0) < 0 && absent(HERALD_ANCHORS_FILE));
    assert(transaction_begin() == 0);
    stage("etc/aegis/anchors", "/lib/old");
    assert(anchor_register("lib/demo/") == 0 && anchor_register("lib/demo/") == 0);
    assert(equals(HERALD_TXN_STAGE HERALD_ANCHORS_FILE, "/lib/old\n/lib/demo\n"));
    int fd = txn_owner_open("demo");
    assert(fd >= 0);
    fail_close = 1;
    assert(stage_policy(fd, "demo", "IPC") < 0 && !fail_close);
    assert(stage_policy(fd, "demo", "IPC") == 0 && close(fd) == 0);
    assert(equals(HERALD_TXN_STAGE HERALD_DB_DIR "/owners/demo.list",
                  "etc/aegis/caps.d/demo\n"));
    assert(transaction_finish(0) < 0 && absent(HERALD_TXN_DIR));

    /* A read error in a delete list must not commit the staged replacement. */
    assert(txn_begin() == 0);
    stage("bin/victim", "bad");
    assert(unlink(HERALD_TXN_DIR "/delete") == 0);
    assert(mkdir(HERALD_TXN_DIR "/delete", 0755) == 0);
    assert(txn_commit() < 0 && txn_recover() == 0);
    assert(equals("/bin/victim", "original"));

    /* Preserve the recovery data until the journal can be read completely. */
    put(HERALD_TXN_DIR "/state", "applying\n");
    assert(mkdir(HERALD_TXN_DIR "/journal", 0755) == 0);
    assert(txn_recover() < 0);
    assert(rmdir(HERALD_TXN_DIR "/journal") == 0);
    put(HERALD_TXN_DIR "/journal", "N\tbin/victim");
    assert(txn_recover() < 0 && equals("/bin/victim", "original"));
    put(HERALD_TXN_DIR "/journal", "");
    assert(txn_recover() == 0 && absent(HERALD_TXN_DIR));
}

int main(int argc, char **argv)
{
    if (argc != 2 || chroot(argv[1]) != 0 || chdir("/") != 0) {
        perror("herald state test chroot (run as root)");
        return 1;
    }

    test_db_commands();
    put("/bin/victim", "original");
    put("/var/lib/herald/transaction/state", "applying\n");
    put("/var/lib/herald/transaction/journal", "R\tbin/victim\n");
    put("/var/lib/herald/transaction/backup/bin/victim", "unsigned replacement");
    put("/var/lib/herald/owners/demo.list", "bin/victim\n");
    put("/var/lib/herald/db", "demo\t999\tdemo\tforged\n");
    put("/var/lib/lorica-update/pending", "forged\n");
    assert(txn_recover() == 0);
    assert(equals("/bin/victim", "original"));
    assert(equals("/var/lib/herald/transaction/state", "applying\n"));
    put("/var/lib/herald/transaction/journal", "N\tbin/victim\n");
    assert(txn_recover() == 0);
    assert(equals("/bin/victim", "original"));
    herald_db_entry_t entry;
    assert(db_find("demo", &entry) == 0);
    test_remove();
    test_transaction_io();
    test_writeback();

    entry = (herald_db_entry_t){.id = "demo", .version = "1", .exec = "demo"};
    assert(db_put(&entry) == 0);
    herald_db_entry_t other = {.id = "other", .version = "1", .exec = "other"};
    assert(db_put(&other) == 0);
    assert(txn_begin() == 0);
    assert(txn_remove_owned("demo") == 1); /* no protected owner list */
    assert(txn_commit() == 0);
    assert(equals("/bin/victim", "original"));
    demo_version("1");

    /* New-path commit and stale ownership deletion use the same transaction. */
    put("/bin/demo", "old");
    put("/bin/stale", "obsolete");
    put(HERALD_DB_DIR "/owners/demo.list", "bin/demo\nbin/stale\n");
    assert(txn_begin() == 0);
    stage("bin/demo", "new");
    int owner = txn_owner_open("demo");
    assert(owner >= 0 && txn_owner_add(owner, "bin/demo") == 0);
    assert(fsync(owner) == 0 && close(owner) == 0);
    char owner_path[768];
    assert(txn_stage_path(owner_path, sizeof(owner_path),
                         &HERALD_DB_DIR "/owners/demo.list"[1]) == 0);
    assert(txn_remove_stale("demo", owner_path) == 0);
    assert(db_set_path(HERALD_TXN_STAGE HERALD_DB_PATH) == 0);
    strcpy(entry.version, "2");
    assert(db_put(&entry) == 0);
    demo_version("2");
    assert(db_set_path(NULL) == 0);
    demo_version("1");
    assert(equals("/bin/demo", "old"));
    assert(equals("/bin/stale", "obsolete"));
    assert(equals(HERALD_DB_DIR "/owners/demo.list", "bin/demo\nbin/stale\n"));
    assert(txn_commit() == 0);
    assert(equals("/bin/demo", "new"));
    assert(absent("/bin/stale"));
    demo_version("2");
    assert(equals(HERALD_DB_DIR "/owners/demo.list", "bin/demo\n"));
    assert(absent(HERALD_TXN_DIR));

    /* Failure to read a replacement owner list does not make every file stale. */
    assert(txn_begin() == 0);
    assert(txn_remove_stale("demo", HERALD_TXN_STAGE) < 0);
    assert(equals(HERALD_TXN_DIR "/delete", ""));
    assert(txn_abort() == 0 && absent(HERALD_TXN_DIR));

    /* Deletions run before staged replacements. A failed replacement must
     * restore the deleted payload and its ownership list before returning. */
    assert(symlink("/bin", "/redirected") == 0);
    assert(txn_begin() == 0);
    assert(txn_remove_owned("demo") == 0);
    stage("redirected/victim", "replacement");
    assert(txn_commit() < 0);
    assert(equals("/bin/demo", "new"));
    assert(equals(HERALD_DB_DIR "/owners/demo.list", "bin/demo\n"));
    assert(txn_recover() == 0);
    assert(absent(HERALD_TXN_DIR));
    assert(equals("/bin/demo", "new"));
    assert(equals("/bin/victim", "original"));

    /* Interrupted protected recovery restores the backup and leaves legacy bait. */
    put(HERALD_TXN_DIR "/state", "applying\n");
    put(HERALD_TXN_DIR "/journal", "R\tbin/demo\nN\tbin/extra\n");
    const char *backup = HERALD_TXN_DIR "/backup/bin/demo";
    dirs(backup);
    assert(mkdir(backup, 0755) == 0);
    assert(txn_recover() < 0 && equals("/bin/demo", "new"));
    assert(rmdir(backup) == 0);
    put(backup, "before interruption");
    assert(chmod(backup, 0751) == 0);
    assert(link("/bin/demo", "/bin/alias") == 0);
    put("/bin/extra", "partial");
    mode_t old_mask = umask(0077);
    assert(txn_recover() == 0);
    umask(old_mask);
    struct stat st;
    assert(stat("/bin/demo", &st) == 0 && (st.st_mode & 07777) == 0751);
    assert(equals("/bin/demo", "before interruption"));
    assert(equals("/bin/alias", "new") && unlink("/bin/alias") == 0);
    assert(absent("/bin/extra"));
    assert(absent(HERALD_TXN_DIR));
    assert(equals("/var/lib/herald/transaction/state", "applying\n"));

    /* Pending kernel rollback and completion retain their protected metadata. */
    pending_update("pending replacement");
    assert(txn_rollback() == 0);
    assert(equals("/bin/demo", "before interruption"));
    assert(stat("/bin/demo", &st) == 0 && (st.st_mode & 07777) == 0751);
    demo_version("2");
    assert(absent(HERALD_UPDATE_PENDING));
    assert(absent(HERALD_TXN_DIR));
    pending_update("finished replacement");
    assert(txn_finalize() == 0);
    assert(absent(HERALD_UPDATE_PENDING));
    assert(absent(HERALD_TXN_DIR));
    assert(txn_recover() == 0);
    assert(equals("/bin/demo", "finished replacement"));
    demo_version("3");

    /* Removing an installed package must preserve unrelated packages. */
    assert(txn_begin() == 0 && txn_remove_owned("demo") == 0);
    assert(db_set_path(HERALD_TXN_STAGE HERALD_DB_PATH) == 0);
    assert(db_remove("demo") == 0 && db_find("demo", &entry) == 0);
    assert(db_set_path(NULL) == 0);
    demo_version("3");
    assert(equals("/bin/demo", "finished replacement"));
    assert(equals(HERALD_DB_DIR "/owners/demo.list", "bin/demo\n"));
    assert(txn_commit() == 0);
    assert(absent("/bin/demo"));
    assert(absent(HERALD_DB_DIR "/owners/demo.list"));
    assert(absent(HERALD_TXN_DIR));
    assert(db_find("demo", &entry) == 0);
    assert(equals(HERALD_DB_PATH, "other\t1\tother\t\n"));
    assert(equals("/bin/victim", "original"));
    puts("herald state: forged legacy inputs ignored; protected commit/recovery/rollback/owners PASS");
    return 0;
}
