/* useradd — create a login account (and, by default, its home directory).
 *
 * LoricaOS has no ambient root: creating an account is a privileged action
 * that writes /etc/shadow (kernel gates any open of it on CAP_KIND_AUTH) and
 * chowns the new home (CAP_KIND_SETUID + INSTALL). Authorization enters the
 * allowlisted admin principal in place, not an inherited elevated shell.
 *
 * The primary user (uid 0) is created by the installer; useradd adds further
 * users, assigned the next free uid at/above 1000, each in a private group
 * (gid = uid). A home is created unless -M is given (LoricaOS creates a home
 * whenever an account is created; -m is accepted for familiarity and implied).
 *
 *   useradd [-m|-M] [-s <shell>] <username>
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

#include "libinstall.h"
#include "password_input.h"

#ifndef O_APPEND
#define O_APPEND 0x400
#endif

#define DEFAULT_SHELL "/bin/stsh"
#define UID_MIN       1000

#define PASSWD_SIZE 256

/* login reads passwd into 256 bytes. Never append after a partial record
 * or a failed scan. Check shadow and group too, since a failed provisioning
 * run can leave entries in just one file. UID and private GID must be free. */
static int scan_accounts(const char *path, const char *username, int *max_id)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "useradd: cannot read %s\n", path);
        return -1;
    }
    char line[1024];
    int line_size = !strcmp(path, "/etc/passwd") ? PASSWD_SIZE : sizeof(line);
    int invalid = 0, taken = 0;
    while (fgets(line, line_size, f)) {
        if (!strchr(line, '\n')) { invalid = 1; break; }
        if (line[0] == '#' || line[0] == '\n') continue;
        char *colon = strchr(line, ':');
        if (!colon) { invalid = 1; break; }
        *colon = '\0';
        if (!strcmp(line, username)) { taken = 1; break; }
        if (!max_id) continue;  /* shadow has no numeric ID */
        char *p = strchr(colon + 1, ':');
        if (!p || p[1] < '0' || p[1] > '9') { invalid = 1; break; }
        char *end;
        errno = 0;
        long id = strtol(p + 1, &end, 10);
        if (errno || *end != ':' || id > UINT16_MAX) { invalid = 1; break; }
        if (id > *max_id) *max_id = (int)id;
    }
    if (ferror(f)) invalid = 1;
    if (fclose(f) != 0) invalid = 1;
    if (invalid)
        fprintf(stderr, "useradd: incomplete or invalid %s\n", path);
    else if (taken)
        fprintf(stderr, "useradd: '%s' already exists in %s\n", username, path);
    return invalid || taken ? -1 : 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--admin-ready") &&
        install_admin_enter("/bin/useradd", &argc, &argv, NULL) != 0) {
        fprintf(stderr, "useradd: administrator authorization failed\n");
        return 1;
    }

    int make_home = 1;                         /* default: always create home */
    const char *shell = DEFAULT_SHELL;
    const char *username = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-m") == 0)        make_home = 1;   /* implied */
        else if (strcmp(argv[i], "-M") == 0)   make_home = 0;
        else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc)
            shell = argv[++i];
        else if (argv[i][0] == '-') {
            fprintf(stderr, "useradd: unknown option '%s'\n", argv[i]);
            return 2;
        } else if (!username) {
            username = argv[i];
        } else {
            fprintf(stderr, "useradd: unexpected argument '%s'\n", argv[i]);
            return 2;
        }
    }

    if (!username) {
        fprintf(stderr, "usage: useradd [-m|-M] [-s <shell>] <username>\n");
        return 2;
    }
    if (!install_username_valid(username)) {
        fprintf(stderr, "useradd: invalid username "
                        "(need [a-z_][a-z0-9_-]*, max 31)\n");
        return 1;
    }

    /* The separate admin credential authorizes principal 0. This does not
     * claim that a new account's own password authenticated that principal. */
    if (install_admin_enter("/bin/useradd", &argc, &argv, NULL) != 0) {
        fprintf(stderr, "useradd: admin authorization required.\n");
        return 1;
    }

    int max_id = UID_MIN - 1;
    if (scan_accounts("/etc/passwd", username, &max_id) ||
        scan_accounts("/etc/group", username, &max_id) ||
        scan_accounts("/etc/shadow", username, NULL))
        return 1;
    /* Aegis stores ext2 owner and group IDs in 16 bits. */
    if (max_id == UINT16_MAX) {
        fprintf(stderr, "useradd: no higher uid/gid available\n");
        return 1;
    }
    int uid = max_id + 1;
    char passwd[PASSWD_SIZE];
    int n = snprintf(passwd, sizeof(passwd), "%s:x:%d:%d:%s:/home/%s:%s\n",
                     username, uid, uid, username, username, shell);
    if (shell[0] != '/' || strpbrk(shell, ":\r\n") ||
        n < 0 || n >= (int)sizeof(passwd)) {
        fprintf(stderr, "useradd: invalid shell or passwd entry too long\n");
        return 1;
    }

    char pw[128], confirm[128];
    int rc = 1;
    int len = install_prompt("New password: ", pw, sizeof(pw), INPUT_MASKED);
    if (len < 0) goto out;
    if (len == 0) {
        fprintf(stderr, "useradd: empty password\n");
        goto out;
    }
    if (install_prompt("Retype password: ", confirm, sizeof(confirm), INPUT_MASKED) < 0)
        goto out;
    if (strcmp(pw, confirm) != 0) {
        fprintf(stderr, "useradd: passwords do not match\n");
        goto out;
    }

    char hash[256];
    if (install_hash_password(pw, hash, sizeof(hash)) < 0) {
        fprintf(stderr, "useradd: crypt() failed\n");
        goto out;
    }

    char shadow[512], group[80];
    n = snprintf(shadow, sizeof(shadow), "%s:%s:19814:0:99999:7:::\n", username, hash);
    if (n < 0 || n >= (int)sizeof(shadow) || !hash[0] || strpbrk(hash, ":\r\n")) {
        fprintf(stderr, "useradd: invalid shadow record\n");
        goto out;
    }
    n = snprintf(group, sizeof(group), "%s:x:%d:\n", username, uid);
    if (n < 0 || n >= (int)sizeof(group)) {
        fprintf(stderr, "useradd: invalid group record\n");
        goto out;
    }

    /* Append only to the existing databases. Publish the login last, after
     * both supporting records have been flushed and closed. */
    const struct { const char *path, *text; } records[] = {
        { "/etc/group", group },
        { "/etc/shadow", shadow },
        { "/etc/passwd", passwd },
    };
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); i++) {
        if (install_write_account_file(records[i].path, records[i].text, O_APPEND, 0)) {
            fprintf(stderr, "useradd: could not save %s, check for partial account "
                            "records before retrying\n", records[i].path);
            goto out;
        }
    }

    if (make_home) {
        char home[80];
        snprintf(home, sizeof(home), "/home/%s", username);
        if (install_make_home(home, uid, uid) < 0) {
            fprintf(stderr, "useradd: could not provision %s; account files "
                            "were written, repair the home before login\n", home);
            goto out;
        }
    }

    printf("useradd: created '%s' (uid %d)%s\n",
           username, uid, make_home ? " with home" : "");
    rc = 0;
out:
    wipe_secret(pw, sizeof(pw));
    wipe_secret(confirm, sizeof(confirm));
    return rc;
}
