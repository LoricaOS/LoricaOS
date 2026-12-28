/* captest checks the baseline policy with ordinary userland calls.
 * The boot service runs before login. The migration test repeats the
 * checks in a logged-in shell and tests explicit elevation separately.
 * A missing path or syscall is a broken test, never a policy denial.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/syscall.h>

#define SYS_BLKDEV_LIST 510
#define SYS_FB_FLUSH    515

static int g_pass;
static int g_total;

static void
expect_denied(const char *name, int expected, long rc)
{
    int error = errno;
    g_total++;
    if (rc == -1 && error == expected) {
        g_pass++;
        printf("[CAPTEST] %s: PASS (denied) errno=%d\n", name, error);
    } else {
        printf("[CAPTEST] %s: FAIL (rc=%ld errno=%d expected=%d)\n",
               name, rc, rc < 0 ? error : 0, expected);
    }
}

/* A benign no-op must SUCCEED (rc == 0) — proves the rule isn't blanket-deny. */
static void
expect_allowed(const char *name, long rc)
{
    g_total++;
    if (rc == 0) {
        g_pass++;
        printf("[CAPTEST] %s: PASS (allowed)\n", name);
    } else {
        printf("[CAPTEST] %s: FAIL (rc=%ld)\n", name, rc);
    }
}

int
main(int argc, char **argv)
{
    /* Positive mode: `captest disk` — run ONLY the elevated DISK_ADMIN check.
     * Expected to be invoked from an admin-elevated shell, where DISK_ADMIN
     * (declared in caps.d/captest) is now granted, so blkdev-list must SUCCEED. */
    if (argc == 2 && !strcmp(argv[1], "disk")) {
        char buf[64];
        long rc = syscall(SYS_BLKDEV_LIST, buf, (long)sizeof(buf));
        /* rc >= 0 == device count == DISK_ADMIN was granted. */
        if (rc >= 0) {
            printf("[CAPTEST] disk-elevated: PASS (allowed rc=%ld)\n", rc);
            printf("[CAPTEST] DISK PASS\n");
            return 0;
        }
        printf("[CAPTEST] disk-elevated: FAIL (DENIED rc=%ld) — admin "
               "elevation did not grant DISK_ADMIN\n", rc);
        printf("[CAPTEST] DISK FAIL\n");
        return 1;
    }

    /* Positive mode: `captest auth` — the AUTH/POWER counterpart to `disk`.
     * Both are declared ADMIN-tier in caps.d/captest and, since the 2026-07-24
     * audit follow-up, both are admin_session-gated rather than granted on mere
     * `authenticated`. Invoke from an admin-elevated shell: they must now be
     * GRANTED, proving the gate is a real elevation check and not a blanket
     * deny (the negative half lives in the baseline run below). */
    if (argc == 2 && !strcmp(argv[1], "auth")) {
        int ok = 1;

        /* AUTH: /etc/shadow is inode-gated on CAP_KIND_AUTH in vfs_open.
         * Read-only — this never mutates the credential file. */
        int fd = open("/etc/shadow", O_RDONLY);
        if (fd >= 0) {
            printf("[CAPTEST] auth-elevated: PASS (allowed)\n");
            close(fd);
        } else {
            printf("[CAPTEST] auth-elevated: FAIL (DENIED) — admin elevation "
                   "did not grant AUTH\n");
            ok = 0;
        }

        /* Verify a real change and restore the original hostname even if
         * the first readback fails. A successful no-op is insufficient. */
        char oldhn[128], current[128];
        int changed = 0, restored = 0;
        if (gethostname(oldhn, sizeof oldhn) == 0) {
            const char *probe = strcmp(oldhn, "captest-probe") ? "captest-probe" : "captest-alt";
            if (sethostname(probe, strlen(probe)) == 0) {
                changed = gethostname(current, sizeof current) == 0 && !strcmp(current, probe);
                restored = sethostname(oldhn, strlen(oldhn)) == 0 &&
                           gethostname(current, sizeof current) == 0 && !strcmp(current, oldhn);
            }
        }
        if (changed && restored)
            printf("[CAPTEST] power-elevated: PASS (allowed)\n");
        else {
            printf("[CAPTEST] power-elevated: FAIL (change or restore)\n");
            ok = 0;
        }

        printf("[CAPTEST] AUTH %s\n", ok ? "PASS" : "FAIL");
        return ok ? 0 : 1;
    }

    if (argc != 1) {
        fprintf(stderr, "usage: captest [disk|auth]\n");
        return 2;
    }

    printf("[CAPTEST] start (baseline-caps probe)\n");

    /* setuid to a foreign identity: no SETUID cap and no authenticated
     * binding -> must be refused (no ambient root by the back door). */
    expect_denied("setuid-foreign", EACCES, setuid(31337));

    /* setuid to the current uid is a no-op and must be permitted — confirms
     * the deny above is the binding rule, not a blanket refusal. */
    expect_allowed("setuid-noop", setuid(getuid()));

    /* POWER: sethostname needs CAP_KIND_POWER. captest DECLARES `admin POWER`,
     * which since the 2026-07-24 audit follow-up is admin_session-gated — so
     * this run (not elevated) must still be refused. See the header note on
     * what this proves under vigil vs. under a login shell. */
    expect_denied("sethostname-power", EPERM,
                  sethostname("captest-probe", 13));

    /* NET_SOCKET: an AF_INET socket needs CAP_KIND_NET_SOCKET. (AF_UNIX is
     * intentionally allowed by baseline IPC, so it is not tested here.) */
    expect_denied("socket-inet", EPERM,
                  socket(AF_INET, SOCK_STREAM, 0));

    /* AUTH: /etc/shadow is gated on CAP_KIND_AUTH at the resolved inode.
     * captest DECLARES `admin AUTH`, admin_session-gated as of the 2026-07-24
     * follow-up, so an unelevated run must still be refused. This is the check
     * that would have caught useradd/usermod holding AUTH on mere login. */
    expect_denied("open-shadow", EACCES,
                  open("/etc/shadow", O_RDONLY));

    /* INSTALL / trusted-path protection: creating a file in /bin must require
     * CAP_KIND_INSTALL — this is what makes the /bin granting anchor
     * unforgeable. */
    expect_denied("create-in-bin", EPERM,
                  open("/bin/.captest_forge", O_CREAT | O_WRONLY, 0644));

    /* /sbin must be just as protected as /bin (it is also a granting anchor).
     * If /sbin were absent/unprotected this would let an attacker stage a
     * forged binary there and inherit caps by basename. */
    expect_denied("create-in-sbin", EPERM,
                  open("/sbin/.captest_forge", O_CREAT | O_WRONLY, 0644));

    /* /etc/aegis (policy + anchors live here) must be install-protected too. */
    expect_denied("create-in-etc-aegis", EPERM,
                  open("/etc/aegis/.captest_forge", O_CREAT | O_WRONLY, 0644));

    /* Recovery inputs must remain INSTALL-gated even for the uid-0 owner. */
    int dbfd = open("/etc/aegis/herald/db", O_RDONLY);
    char first;
    int readable = dbfd >= 0 && read(dbfd, &first, 1) == 1;
    if (dbfd >= 0 && close(dbfd) != 0) readable = 0;
    expect_allowed("herald-db-readable", readable ? 0 : -1);
    expect_denied("herald-state-create", EPERM,
                  mkdir("/etc/aegis/herald/transaction", 0755));
    expect_denied("herald-db-write", EPERM,
                  open("/etc/aegis/herald/db", O_WRONLY | O_APPEND));
    expect_denied("herald-db-unlink", EPERM, unlink("/etc/aegis/herald/db"));
    expect_denied("herald-db-rename", EPERM,
                  rename("/etc/aegis/herald/db", "/home/live/.herald-db"));
    expect_denied("herald-db-hardlink", EPERM,
                  link("/etc/aegis/herald/db", "/home/live/.herald-db"));
    expect_denied("herald-state-symlink", EPERM,
                  symlink("/tmp", "/etc/aegis/herald/transaction"));
    expect_denied("herald-pending-forge", EPERM,
                  open("/etc/aegis/update/pending", O_CREAT | O_WRONLY, 0644));

    /* FB: sys_fb_flush now requires CAP_KIND_FB (T1 cap-completeness fix). A
     * baseline process must not be able to drive scanout presentation. */
    expect_denied("fb-flush", EPERM, syscall(SYS_FB_FLUSH, 0L));

    /* Both unauthenticated and ordinary logged-in sessions lack DISK_ADMIN. */
    {
        char buf[64];
        expect_denied("blkdev-list", EPERM,
                      syscall(SYS_BLKDEV_LIST, buf, (long)sizeof(buf)));
    }

    if (g_pass == g_total)
        printf("[CAPTEST] ALL PASS (%d/%d)\n", g_pass, g_total);
    else
        printf("[CAPTEST] FAIL (%d/%d)\n", g_pass, g_total);
    return g_pass == g_total ? 0 : 1;
}
