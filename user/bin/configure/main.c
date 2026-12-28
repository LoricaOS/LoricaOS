/* user/bin/configure/main.c — "Configure LoricaOS" first-boot setup.
 *
 * The Raspberry Pi image is FLASHED to disk (no installer ISO / no install
 * step), so it ships with no user account. This runs once on first boot to let
 * the owner pick their username and password, then forces the greeter on every
 * subsequent boot (removes the live autologin). It is a thin UI over libinstall
 * — the same credential writer the x86 installer uses — minus every disk op.
 *
 * The primary account is uid 0 (LoricaOS has no "root": uid 0 is the first user
 * and carries no kernel power — authority is capabilities). install_write_
 * credentials writes /etc/passwd + /etc/shadow + /etc/group + the /etc/aegis/
 * admin elevation credential + the home dir in one call; the admin credential
 * defaults to the user's own password (sudo-style: re-type your own password to
 * elevate), changeable later with adminpw. For *additional* accounts the system
 * ships useradd/passwd/etc.
 *
 * Authority: runs with CAP_KIND_AUTH + CAP_KIND_INSTALL via the FIRST-BOOT
 * EXCEPTION — caps.d/configure declares the `firstboot` tier, which the kernel
 * grants only while /etc/aegis/configured is absent (g_first_boot). That is what
 * lets it write the /etc/aegis tree on a machine with no account and thus no
 * admin session to elevate. Writing /etc/aegis/configured at the end flips the
 * exception off on every later boot — a one-shot grant.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../../lib/first_boot.h"
#include "libinstall.h"
#include "password_input.h"

#define AUTOLOGIN_FILE  "/etc/aegis/autologin"

int main(void)
{
    /* Idempotent: if already configured, do nothing (vigil also guards this,
     * but never trust a single gate on the account-setup path). */
    if (access(CONFIGURED_MARK, F_OK) == 0) {
        printf("LoricaOS is already configured.\n");
        return 0;
    }
    if (errno != ENOENT) {
        perror("configure: cannot check " CONFIGURED_MARK);
        return 1;
    }

    printf("\n");
    printf("  +-----------------------------------------+\n");
    printf("  |           Configure LoricaOS            |\n");
    printf("  +-----------------------------------------+\n\n");
    printf("Welcome. Let's create your account.\n");
    printf("(You are the primary user — uid 0. LoricaOS has no separate root;\n");
    printf(" authority comes from capabilities, not from being uid 0.)\n\n");

    char user[64];
    for (;;) {
        if (install_prompt("Username: ", user, sizeof user, INPUT_PLAIN) < 0)
            return 1;
        if (install_username_valid(user)) break;
        printf("  Invalid name. Use a-z, 0-9, '_' or '-', starting with a letter"
               " or '_', <=31 chars.\n");
    }

    char pw[128], confirm[128];
    for (;;) {
        int len = install_prompt("Password: ", pw, sizeof pw, INPUT_MASKED);
        if (len < 0) return 1;
        if (len == 0) {
            printf("  Empty password rejected.\n"); continue;
        }
        len = install_prompt("Confirm password: ", confirm, sizeof confirm, INPUT_MASKED);
        int match = len >= 0 && strcmp(pw, confirm) == 0;
        wipe_secret(confirm, sizeof confirm);
        if (match) break;
        wipe_secret(pw, sizeof pw);
        if (len < 0) return 1;
        printf("  Passwords do not match. Try again.\n");
    }

    char hash[256];
    int hrc = install_hash_password(pw, hash, sizeof hash);
    wipe_secret(pw, sizeof pw);
    if (hrc != 0) {
        fprintf(stderr, "\nError: could not hash the password. Nothing was written.\n");
        return 1;
    }

    /* Remove live autologin before creating a user it could log in as. */
    if (remove_boot_file(AUTOLOGIN_FILE) != 0) {
        perror("configure: cannot disable autologin");
        wipe_secret(hash, sizeof hash);
        return 1;
    }

    /* Write the account + the /etc/aegis/admin elevation credential (defaults to
     * the user's own hash — pass NULL) + the home dir, in one call. Needs
     * CAP_KIND_AUTH + CAP_KIND_INSTALL, held here via the first-boot exception. */
    int rc = install_write_credentials(user, hash, NULL);
    wipe_secret(hash, sizeof hash);
    if (rc != 0) {
        fprintf(stderr, "\nError: account setup failed. Some files may have been written.\n");
        return 1;
    }

    if (mark_configured() != 0) {
        perror("configure: account written but setup incomplete, cannot save " CONFIGURED_MARK);
        return 1;
    }

    /* The marker disables the exception. Drop the policy too, leaving
     * the running binary inert. PID 1 has no grant to unlink it after exit. */
    if (remove_boot_file("/etc/aegis/caps.d/configure") == 0)
        sync();
    else
        perror("configure: warning: could not remove inactive first-boot grant");

    printf("\nOK: Account '%s' created and LoricaOS configured.\n", user);
    printf("  You'll log in with this password from now on"
           " (re-type it to elevate to admin).\n\n");
    return 0;
}
