/* adminpw — change the admin credential, or reset a named login with
 * `adminpw --login USER`. Neither operation changes boot-time unlock.
 *
 * LoricaOS has no root: admin actions are authorized by this separate
 * credential (verified by `login --admin-exec`), which the installer seeds
 * from the account password unless a separate one was chosen. This tool
 * is the post-install way to change it.
 *
 * Flow mirrors the CLI installer's in-place elevation model:
 *   1. Reexec trusted login with a fixed adminpw target, verify the CURRENT
 *      admin password, bind/switch to administrative principal 0, SELF-elevate,
 *      then exec this tool in the same process. The kernel derives our caps:
 *      INSTALL because /etc/aegis/admin is an install-protected inode,
 *      AUTH because the kernel gates ANY open of the credential file on
 *      CAP_KIND_AUTH (it is shadow-grade sensitive).
 *   2. Prompt for the new password twice and hash it with libinstall.
 *
 * Ordinary invocation re-prompts even with live admin authority. The internal
 * marker is a UX loop guard, not proof of reauthentication; already-authorized
 * callers may forge it, but it never grants missing authority.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

#include "libinstall.h"
#include "admin_targets.h"

#define ADMIN_CRED_FILE "/etc/aegis/admin"

/* Read through the line ending. A truncated prefix or EOF is not a password. */
static int read_password(const char *prompt, char *buf, int bufsz)
{
    struct termios t = {0};
    int have_tty = (tcgetattr(0, &t) == 0);
    if (!have_tty && errno != ENOTTY) return -1;
    if (have_tty) {
        struct termios raw = t;
        raw.c_lflag &= ~(unsigned)(ECHO | ICANON | ISIG);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(0, TCSANOW, &raw)) return -1;
    }
    printf("%s", prompt);
    fflush(stdout);
    int i = 0, invalid = 0, rc = -1;
    for (;;) {
        unsigned char c;
        ssize_t n = read(0, &c, 1);
        if (n < 0 && errno == EINTR) continue;
        if (n != 1 || c == 3 || c == 4 || c == 27) break;
        if (c == '\n' || c == '\r') {
            if (!invalid) rc = i;
            break;
        }
        if (invalid) continue;
        if (c == '\b' || c == 127) {
            if (i > 0) {
                i--;
                if (have_tty) write(1, "\b \b", 3);
            }
            continue;
        }
        if (c < 32 || c > 126 || i >= bufsz - 1) {
            invalid = 1;
            continue;
        }
        buf[i++] = c;
        if (have_tty) write(1, "*", 1);
    }
    buf[i] = '\0';
    printf("\n");
    if (have_tty && tcsetattr(0, TCSANOW, &t)) return -1;
    return rc;
}

/* Keep the kernel's protected shadow inode and all unrelated bytes intact.
 * Setup and useradd use the same fixed-width SHA-512 crypt representation.
 * Refuse ambiguous, locked, truncated or differently sized records rather
 * than truncating the file or shifting subsequent accounts. */
static int replace_login(FILE *shadow, const char *user, const char *hash)
{
    char line[1024], prior[256], check[256];
    off_t start = 0, slot = -1;
    size_t len = strlen(hash), name_len = strlen(user);
    int fd = fileno(shadow), rc = -1;
    if (len >= sizeof(prior) || strncmp(hash, "$6$", 3)) return -1;
    while (fgets(line, sizeof(line), shadow)) {
        size_t n = strlen(line);
        if (!n || line[n-1] != '\n') goto out;
        if (n > name_len && !memcmp(line, user, name_len) && line[name_len] == ':') {
            char *field = line + name_len + 1;
            if (slot >= 0 || strncmp(field, "$6$", 3) || strchr(field, ':') != field + len)
                goto out;
            slot = start + name_len + 1;
            memcpy(prior, field, len);
        }
        start += n;
    }
    if (ferror(shadow) || slot < 0 ||
        pread(fd, check, len, slot) != (ssize_t)len || memcmp(check, prior, len))
        goto out;
    ssize_t written = pwrite(fd, hash, len, slot);
    if (written == (ssize_t)len && fsync(fd) == 0 &&
        pread(fd, check, len, slot) == (ssize_t)len && !memcmp(check, hash, len)) {
        rc = 0;
    } else if (written > 0) {
        if (pwrite(fd, prior, len, slot) != (ssize_t)len || fsync(fd))
            fprintf(stderr, "adminpw: could not restore the prior login; keep this session open\n");
    }
out:
    install_wipe(line, sizeof(line));
    install_wipe(prior, sizeof(prior));
    install_wipe(check, sizeof(check));
    return rc;
}

static int change_admin(const char *hash)
{
    int fd = open(ADMIN_CRED_FILE, O_WRONLY | O_TRUNC);
    if (fd < 0) {
        perror("adminpw: cannot open admin credential");
        return 1;
    }
    char line[300];
    int n = snprintf(line, sizeof(line), "%s\n", hash);
    int ok = write(fd, line, (size_t)n) == n && fsync(fd) == 0;
    install_wipe(line, sizeof(line));
    if (close(fd) != 0 || !ok || chmod(ADMIN_CRED_FILE, 0600) != 0) {
        printf("adminpw: credential finalization failed\n");
        return 1;
    }
    sync();

    printf("Admin password changed.\n");
    return 0;
}

int main(int argc, char **argv)
{
    /* Apply the live-media rule on both ordinary and re-exec entry.
     * --login updates a different database and keeps its existing checks. */
    if (argc == 1 || (argc == 2 && !strcmp(argv[1], ADMIN_READY_MARKER))) {
        int live = install_live_boot();
        if (live != 0) {
            fputs(live < 0 ? "adminpw: cannot determine boot mode.\n" :
                  "adminpw: the live administrator password is fixed. Change it on the installed system.\n",
                  stderr);
            return 1;
        }
    }
    if (install_admin_enter("/bin/adminpw", &argc, &argv, NULL) != 0) {
        fprintf(stderr, "adminpw: administrator authorization failed\n");
        return 1;
    }
    const char *user = NULL;
    if (argc == 3 && !strcmp(argv[1], "--login") && install_username_valid(argv[2]))
        user = argv[2];
    else if (argc != 1) {
        fprintf(stderr, "usage: adminpw [--login USER]\n");
        return 2;
    }
    if (user) {
        printf("Change the login password for %s.\n", user);
        puts("The administrator password and boot-time disk unlock will not change.");
    } else {
        puts("Change the admin password (authorizes admin actions).");
    }

    char pw[128], confirm[128], hash[256];
    int rc = 1;
    /* Login follows Setup's portable limit. The admin verifier also needs
     * room to read the line terminator before reaching its buffer limit. */
    int limit = user ? INSTALL_PASSWORD_MAX + 1 : (int)sizeof(pw) - 1;
    if (read_password(user ? "New login password: " : "New admin password: ", pw, limit) <= 0 ||
        read_password(user ? "Confirm new login password: " : "Confirm new admin password: ",
                      confirm, limit) <= 0 || strcmp(pw, confirm)) {
        printf("adminpw: enter matching passwords (1-%d printable ASCII characters)\n", limit - 1);
        goto out;
    }
    if (install_hash_password(pw, hash, sizeof(hash)) < 0) {
        puts("adminpw: could not prepare password");
        goto out;
    }
    if (!user) {
        rc = change_admin(hash);
        goto out;
    }
    FILE *shadow = fopen("/etc/shadow", "r+");
    if (!shadow) {
        perror("adminpw: cannot open login database");
        goto out;
    }
    int changed = replace_login(shadow, user, hash);
    if (fclose(shadow) || changed) {
        fputs("adminpw: could not update login; check the account and storage\n", stderr);
        goto out;
    }
    puts("Login password changed. Admin and disk unlock passwords are unchanged.");
    rc = 0;
out:
    install_wipe(pw, sizeof(pw));
    install_wipe(confirm, sizeof(confirm));
    install_wipe(hash, sizeof(hash));
    return rc;
}
