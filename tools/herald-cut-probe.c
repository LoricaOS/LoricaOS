/* Link only into the private installed copy of Herald. Stop after one
 * successful namespace operation, never before administrator entry.
 * No production switches, additional privileges or package signer. */
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "transaction.h"

int __real_rename(const char *, const char *);
int __real_unlink(const char *);

static void checkpoint(const char *name)
{
    char selected[32];
    FILE *f = fopen(HERALD_DB_DIR "/cut", "r");
    if (!f) return;
    int match = fgets(selected, sizeof(selected), f) && !strcmp(selected, name);
    fclose(f);
    if (!match) return;
    /* One shot: the cold boot sees the stopped disk, without host edits. */
    if (__real_unlink(HERALD_DB_DIR "/cut") || syscall(SYS_sync) != 0) _exit(98);
    dprintf(2, "[HERALD-CUT] synced %s\n", name);
    for (;;) sleep(60); /* The host stops this disposable VM here. */
}

int __wrap_rename(const char *src, const char *dst)
{
    int rc = __real_rename(src, dst);
    if (rc) return rc;
    if (!strcmp(dst, HERALD_TXN_DIR "/state")) {
        char state[32];
        FILE *f = fopen(dst, "r");
        if (!f || !fgets(state, sizeof(state), f)) _exit(97);
        fclose(f);
        state[strcspn(state, "\n")] = 0;
        checkpoint(state);
    } else if (!strcmp(src, HERALD_TXN_DIR "/restore.tmp"))
        checkpoint("restore");
    return 0;
}

int __wrap_unlink(const char *path)
{
    int rc = __real_unlink(path);
    if (rc) return rc;
    if (!strcmp(path, "/bin/first")) checkpoint("delete");
    if (!strcmp(path, HERALD_UPDATE_PENDING)) checkpoint("unmarked");
    if (!strcmp(path, HERALD_DB_DIR "/transaction.retired/state"))
        checkpoint("cleanup");
    return 0;
}
