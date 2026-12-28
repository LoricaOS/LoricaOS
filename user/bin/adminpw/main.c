/* adminpw — change the admin-elevation credential (/etc/aegis/admin).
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
 *   2. Prompt for the new password twice, hash (crypt SHA-512), rewrite
 *      the existing credential file with mode 0600 and check the flush.
 *
 * Ordinary invocation re-prompts even with live admin authority. The internal
 * marker is a UX loop guard, not proof of reauthentication; already-authorized
 * callers may forge it, but it never grants missing authority.
 */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

#include "libinstall.h"
#include "password_input.h"

#define ADMIN_CRED_FILE "/etc/aegis/admin"

int main(int argc, char **argv)
{
    if (install_admin_enter("/bin/adminpw", &argc, &argv, NULL) != 0) {
        fprintf(stderr, "adminpw: administrator authorization failed\n");
        return 1;
    }

    if (access(ADMIN_CRED_FILE, F_OK) != 0) {
        printf("adminpw: no admin credential exists (%s)\n", ADMIN_CRED_FILE);
        return 1;
    }

    printf("Change the admin password (authorizes admin actions).\n");

    char pw[128], confirm[128];
    int len = install_prompt("New admin password: ", pw, sizeof(pw), INPUT_MASKED);
    if (len < 0) return 1;
    if (len == 0) {
        printf("adminpw: password cannot be empty\n");
        return 1;
    }
    len = install_prompt("Confirm new admin password: ", confirm, sizeof(confirm),
                         INPUT_MASKED);
    if (len < 0 || strcmp(pw, confirm) != 0) {
        wipe_secret(pw, sizeof(pw));
        wipe_secret(confirm, sizeof(confirm));
        if (len >= 0) printf("adminpw: passwords do not match\n");
        return 1;
    }

    char hash[256];
    int hrc = install_hash_password(pw, hash, sizeof(hash));
    wipe_secret(pw, sizeof(pw));
    wipe_secret(confirm, sizeof(confirm));
    if (hrc < 0) {
        printf("adminpw: crypt() failed\n");
        return 1;
    }

    /* login rejects a full 255-byte read, including the newline. Ensure
     * permissions are correct before truncating the current credential. */
    char line[255];
    int n = snprintf(line, sizeof(line), "%s\n", hash);
    if (n <= 1 || n >= (int)sizeof(line) || strpbrk(hash, "\r\n")) {
        fprintf(stderr, "adminpw: invalid credential record\n");
        return 1;
    }
    if (chmod(ADMIN_CRED_FILE, 0600) != 0 ||
        install_write_account_file(ADMIN_CRED_FILE, line, O_TRUNC, 0) != 0) {
        fprintf(stderr, "adminpw: could not save %s, check the credential "
                        "before ending this session\n", ADMIN_CRED_FILE);
        return 1;
    }

    printf("Admin password changed.\n");
    return 0;
}
