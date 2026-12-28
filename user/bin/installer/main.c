/* user/bin/installer/main.c — LoricaOS text-mode installer
 *
 * Thin UI shell over libinstall.a.  Collects disk choice and
 * credentials from the user via stdin prompts, then hands off to
 * install_run_all() which does the actual work.
 *
 * The UI layer (this file) owns:
 *   - Welcome banner
 *   - Disk enumeration + confirmation
 *   - Interactive password entry
 *   - Printf-based progress callbacks
 *
 * libinstall (../../lib/libinstall) owns:
 *   - GPT writing, rootfs copy, ESP install
 *   - Password hashing and account creation
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>

#include "libinstall.h"
#include "password_input.h"

/* ── Progress callbacks ─────────────────────────────────────────────── */

static void tui_on_step(const char *label, void *ctx)
{
    (void)ctx;
    printf("\n%s... ", label);
    fflush(stdout);
}

static void tui_on_progress(int pct, void *ctx)
{
    (void)ctx;
    if (pct == 100)
        printf("done (100%%)\n");
    else if (pct % 10 == 0)
        printf("%d%% ", pct);
    fflush(stdout);
}

static void tui_on_error(const char *msg, void *ctx)
{
    (void)ctx;
    printf("\nERROR: %s\n", msg);
}

/* ── Password entry (TUI-only) ──────────────────────────────────────── */

/* collect_credentials — prompt for the primary user account and hash the
 * password. LoricaOS has no "root": this user IS uid 0 (the first uid). The
 * admin-elevation credential defaults to the same password (sudo-style), but
 * the user may choose a separate one; *admin_hash is left empty ("") when
 * they don't. Returns 0 on success, -1 on cancel or mismatch. */
static int collect_credentials(char *username, int username_sz,
                               char *user_hash, int user_hash_sz,
                               char *admin_hash, int admin_hash_sz,
                               char *root_pw, int root_pw_sz)
{
    char pw[64], confirm[64], account_pw[64], answer[8];
    int rc = -1;

    printf("\n--- Create your account ---\n");
    printf("This user is uid 0 — the first user. LoricaOS has no separate root;\n");
    printf("admin actions are authorized by the admin password (sudo-style).\n");
    int len = install_prompt("Username: ", username, username_sz, INPUT_PLAIN);
    if (len < 0) goto out;
    if (len == 0) {
        printf("ERROR: username cannot be empty\n");
        goto out;
    }
    if (!install_username_valid(username)) {
        printf("ERROR: username must be a-z/0-9/_/- (max 31, start a-z or _)\n");
        goto out;
    }
    len = install_prompt("Password: ", account_pw, sizeof(account_pw), INPUT_MASKED);
    if (len < 0) goto out;
    if (len == 0) {
        printf("ERROR: password cannot be empty\n");
        goto out;
    }
    if (install_prompt("Confirm password: ", confirm, sizeof(confirm), INPUT_MASKED) < 0)
        goto out;
    if (strcmp(account_pw, confirm) != 0) {
        printf("ERROR: passwords do not match\n");
        goto out;
    }
    if (install_hash_password(account_pw, user_hash, user_hash_sz) < 0) {
        printf("ERROR: crypt() failed\n");
        goto out;
    }

    /* Optional separate admin password (changeable later with `adminpw`). */
    admin_hash[0] = '\0';
    printf("\n--- Admin password ---\n");
    printf("Authorizes admin actions (installer, disk access, system config).\n");
    printf("Press Enter to use your account password.\n");
    len = install_prompt("Admin password (Enter = account password): ",
                         pw, sizeof(pw), INPUT_MASKED);
    if (len < 0) goto out;
    if (len > 0) {
        if (install_prompt("Confirm admin password: ", confirm, sizeof(confirm),
                           INPUT_MASKED) < 0)
            goto out;
        if (strcmp(pw, confirm) != 0) {
            printf("ERROR: admin passwords do not match\n");
            goto out;
        }
        if (install_hash_password(pw, admin_hash, admin_hash_sz) < 0) {
            printf("ERROR: crypt() failed\n");
            goto out;
        }
        printf("The installer will use a separate admin password.\n");
    } else {
        printf("The installer will use your account password for admin actions.\n");
    }

    root_pw[0] = '\0';
    if (install_prompt("Encrypt root filesystem with the account password? [Y/n] ",
                       answer, sizeof(answer), INPUT_PLAIN) < 0)
        goto out;
    if (!answer[0] || !strcasecmp(answer, "y") || !strcasecmp(answer, "yes")) {
        size_t bytes = strlen(account_pw) + 1;
        if (root_pw_sz <= 0 || bytes > (size_t)root_pw_sz) goto out;
        memcpy(root_pw, account_pw, bytes);
        printf("The installer will encrypt the root filesystem. Enter this password at boot.\n");
    } else if (strcasecmp(answer, "n") && strcasecmp(answer, "no")) {
        printf("ERROR: expected yes or no.\n");
        goto out;
    }
    rc = 0;
out:
    /* Don't leave plaintext passwords on the stack after we return. */
    wipe_secret(pw, sizeof(pw));
    wipe_secret(confirm, sizeof(confirm));
    wipe_secret(account_pw, sizeof(account_pw));
    memset(answer,0,sizeof(answer));
    return rc;
}

/* ── Main ───────────────────────────────────────────────────────────── */

int main(int argc, char **argv)
{
    if (install_admin_enter("/bin/installer", &argc, &argv, NULL) != 0) {
        fprintf(stderr, "installer: administrator authorization failed\n");
        return 1;
    }
    /* Restore cooked mode — stsh leaves the terminal in raw mode */
    struct termios cooked;
    if (tcgetattr(0, &cooked) == 0) {
        cooked.c_lflag |= (unsigned)(ECHO | ICANON | ISIG);
        tcsetattr(0, TCSANOW, &cooked);
    }

    printf("\n=== LoricaOS Installer ===\n\n");
    printf("This will install LoricaOS to the selected disk.\n");
    printf("WARNING: All data on the selected disk will be destroyed!\n\n");

    install_target_t targets[INSTALL_MAX_BLKDEVS];
    const char *reason;
    int ndevs = install_list_targets(targets, &reason);
    if (ndevs <= 0) {
        printf("%s\n", reason);
        return 1;
    }

    printf("Available disks:\n");
    for (int i = 0; i < ndevs; i++) {
        const install_blkdev_t *disk = &targets[i].disk;
        printf("  [%d] %s: %llu blocks of %u bytes (%llu MiB)%s%s\n",
               i, disk->name, (unsigned long long)disk->block_count,
               disk->block_size, (unsigned long long)install_disk_mib(disk),
               targets[i].fits_encrypted ? "" : "  [unencrypted only]",
               install_disk_has_aegis(disk->name)
                   ? "  [existing LoricaOS install — will be erased]" : "");
    }

    int target = 0;
    char prompt[80], response[4];
    if (ndevs == 1) {
        snprintf(prompt, sizeof(prompt), "\nInstall to %s? [y/N] ", targets[0].disk.name);
        if (install_prompt(prompt, response, sizeof(response), INPUT_PLAIN) < 1 ||
            (strcasecmp(response, "y") && strcasecmp(response, "yes"))) {
            printf("Aborted.\n");
            return 1;
        }
    } else {
        snprintf(prompt, sizeof(prompt),
                 "\nSelect disk to install to [0-%d] (Enter to abort): ", ndevs - 1);
        int len = install_prompt(prompt, response, sizeof(response), INPUT_PLAIN);
        target = len > 0 && strspn(response, "0123456789") == (size_t)len
                 ? atoi(response) : -1;
        if (target < 0 || target >= ndevs) {
            printf("Aborted.\n");
            return 1;
        }
        printf("Installing to %s — ALL DATA WILL BE DESTROYED.\n",
               targets[target].disk.name);
    }

    /* Collect credentials BEFORE destructive disk ops so a cancel is
     * still safe. */
    char username[64]    = "";
    char user_hash[256]  = "";
    char admin_hash[256] = "";
    char root_pw[64]      = "";
    if (collect_credentials(username, sizeof(username),
                            user_hash, sizeof(user_hash),
                            admin_hash, sizeof(admin_hash),
                            root_pw, sizeof(root_pw)) < 0) {
        printf("Credential collection failed. Aborting.\n");
        return 1;
    }

    if (root_pw[0] && !targets[target].fits_encrypted) {
        wipe_secret(root_pw, sizeof(root_pw));
        printf("Not enough space for an encrypted root filesystem. Aborting.\n");
        return 1;
    }

    install_progress_t prog = {
        .on_step     = tui_on_step,
        .on_progress = tui_on_progress,
        .on_error    = tui_on_error,
        .ctx         = NULL,
    };

    const install_blkdev_t *disk = &targets[target].disk;
    if (install_run_all(disk->name, disk->block_count, disk->block_size,
                        username,
                        user_hash,
                        admin_hash,
                        root_pw,
                        &prog) < 0) {
        wipe_secret(root_pw, sizeof(root_pw));
        printf("\n=== Installation FAILED ===\n");
        return 1;
    }
    wipe_secret(root_pw, sizeof(root_pw));

    printf("\n=== Installation complete! ===\n");
    printf("Remove the ISO and reboot to start LoricaOS from disk.\n\n");
    return 0;
}
