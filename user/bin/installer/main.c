/* LoricaOS console installer. Keep output readable on serial, VGA and PTYs. */
#define _GNU_SOURCE
#include "libinstall.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <termios.h>
#include <unistd.h>

static struct termios original;
static int tty;

static void restore(void)
{
    if (tty) tcsetattr(0, TCSANOW, &original);
}

/* Always consume the line terminator, including on overflow. A prefix of
 * a disk name or a truncated password must never become a valid answer. */
static int prompt(const char *label, char *out, size_t cap, int hidden)
{
    printf("  %s", label);
    fflush(stdout);
    size_t n = 0;
    int invalid = 0;
    for (;;) {
        unsigned char ch;
        ssize_t r = read(0, &ch, 1);
        if (r < 0 && errno == EINTR) continue;
        if (r != 1 || ch == 3 || ch == 4 || ch == 27) {
            puts("");
            return -1;
        }
        if (ch == '\n' || ch == '\r') break;
        if (ch == 8 || ch == 127) {
            if (n && !invalid) {
                out[--n] = 0;
                if (tty) write(1, "\b \b", 3);
            }
            continue;
        }
        if (ch < 32 || ch > 126 || n + 1 >= cap) {
            invalid = 1;
            continue;
        }
        if (!invalid) {
            out[n++] = (char)ch;
            if (tty) write(1, hidden ? "*" : (char *)&ch, 1);
        }
    }
    out[n] = 0;
    puts("");
    if (invalid) {
        printf("  Invalid input. Use up to %zu printable ASCII characters.\n", cap - 1);
        return -1;
    }
    return 0;
}

static int yes_no(const char *label, int default_yes, int *yes)
{
    char answer[8];
    for (;;) {
        if (prompt(label, answer, sizeof(answer), 0)) return -1;
        if (!*answer) { *yes=default_yes; return 0; }
        if (!strcasecmp(answer, "y") || !strcasecmp(answer, "yes")) {
            *yes = 1;
            return 0;
        }
        if (!strcasecmp(answer, "n") || !strcasecmp(answer, "no")) {
            *yes = 0;
            return 0;
        }
        puts("  Please enter yes or no.");
    }
}

static int choose_disk(install_target_t *target)
{
    for (;;) {
        const char *error;
        install_target_t disks[INSTALL_MAX_DEVICES];
        int n = install_targets(disks, &error);
        if (error) printf("  %s\n", error);
        if (n < 0) return -1;
        for (int i = 0; i < n; ++i) {
            install_target_t *t = &disks[i];
            char size[32];
            install_size(size, sizeof(size), t->disk.block_count * t->disk.block_size);
            printf("  %d. %-10s %10s  %s\n", i + 1, t->disk.name, size,
                   t->unavailable ? t->unavailable : t->existing ? "Existing LoricaOS" : "");
        }
        char answer[16];
        if (prompt("Disk number (r = rescan, Enter = cancel): ", answer, sizeof(answer), 0)
            || !*answer) return -1;
        if (!strcasecmp(answer, "r")) continue;
        char *end;
        long index = strtol(answer, &end, 10);
        if (*answer < '1' || *answer > '9' || *end || index < 1 || index > n ||
            disks[index - 1].unavailable) {
            puts("  Choose an available disk by number.");
            continue;
        }
        *target = disks[index - 1];
        return 0;
    }
}

static int account(install_account_t *a)
{
    for (;;) {
        install_wipe(a, sizeof(*a));
        if (prompt("Username: ", a->username, sizeof(a->username), 0) || !*a->username)
            return -1;
        if (!install_username_valid(a->username)) {
            puts("  Use a-z, 0-9, _ or -; start with a letter or underscore.");
            continue;
        }
        if (prompt("Account password: ", a->password, sizeof(a->password), 1) ||
            prompt("Confirm password: ", a->confirm, sizeof(a->confirm), 1) ||
            prompt("Separate admin password (Enter = same): ", a->admin, sizeof(a->admin), 1) ||
            (a->admin[0] && prompt("Confirm admin password: ", a->admin_confirm,
                                   sizeof(a->admin_confirm), 1))) return -1;
        const char *error = install_validate_account(a);
        if (!error) break;
        printf("  %s Please try again.\n", error);
    }
    puts("\n  Encryption uses this account password at every boot.\n"
         "  Changing your login password later will not change the unlock key.");
    if (yes_no("Encrypt the system partition? [Y/n] ",1,&a->encrypted)) return -1;
    return yes_no("Use an experimental ext3 journal instead of ext2? [y/N] ",0,&a->journaled);
}

static void on_step(const char *label, void *ctx)
{
    (void)ctx;
    printf("  %-43s ", label);
    fflush(stdout);
}

static void on_progress(int percent, void *ctx)
{
    (void)ctx;
    if (percent == 100) puts("done");
    else if (percent && percent % 25 == 0) printf("%d%% ", percent);
    fflush(stdout);
}

static void on_error(const char *message, void *ctx)
{
    (void)ctx;
    printf("\n  %s\n", message);
}

int main(int argc, char **argv)
{
    if (install_admin_enter("/bin/installer", &argc, &argv, NULL) != 0) {
        fprintf(stderr, "installer: administrator authorization failed\n");
        return 1;
    }
    tty = tcgetattr(0, &original) == 0;
    if (tty) {
        struct termios raw = original;
        raw.c_lflag &= ~(ECHO | ICANON | ISIG);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(0, TCSANOW, &raw) || atexit(restore)) {
            restore();
            return 1;
        }
    }
    puts("\n  LoricaOS  /  Installation\n"
         "  ------------------------------------------------------------\n"
         "  Only the disk you confirm will be erased.\n"
         "  Press Esc to cancel before installation starts.\n"
         "\n  1 / 4    Choose a disk");
    install_target_t target;
    install_account_t a = {0};
    if (choose_disk(&target)) goto cancel;
    puts("\n  2 / 4    Create your account");
    if (account(&a)) goto cancel;
    char size[32], answer[16];
    install_size(size, sizeof(size), target.disk.block_count * target.disk.block_size);
    printf("\n  3 / 4    Review and confirm\n"
           "  ------------------------------------------------------------\n"
           "  Erase disk      %s  (%s)%s\n"
           "  Boot            %s, GPT with 8 MiB EFI partition\n"
           "  Filesystem      %s up to 2 TiB; excess space is unused\n"
           "  Account         %s\n"
           "  Administrator   %s\n"
           "  Encryption      %s\n\n"
           "  ALL DATA ON %s WILL BE LOST. This cannot be undone.\n",
           target.disk.name, size, target.existing ? "  Existing LoricaOS" : "",
           target.bios ? "UEFI or BIOS" : "UEFI required",
           a.journaled ? "ext3 (journaled)" : "ext2",
           a.username, a.admin[0] ? "Separate password" : "Account password",
           a.encrypted ? "On - keep the original account password for boot" : "Off",
           target.disk.name);
    if (prompt("Type the exact disk name to erase it: ", answer, sizeof(answer), 0) ||
        !install_confirmed(&target, answer)) goto cancel;
    puts("\n  4 / 4    Installing LoricaOS\n  Keep the computer powered on.\n");
    int encrypted = a.encrypted;
    char login[sizeof(a.username)];
    snprintf(login, sizeof(login), "%s", a.username);
    install_progress_t progress = {
        .on_step = on_step, .on_progress = on_progress, .on_error = on_error
    };
    if (install_run_all(&target, answer, &a, &progress)) {
        printf("\n  Installation failed. %s\n", progress.writes_started ?
               "The disk may be incomplete. Do not boot it." : "No disk was changed.");
        puts("  After resolving the error, run installer again from the live media.");
        return 1;
    }
    install_size(size, sizeof(size), progress.filesystem_bytes);
    printf("\n  Installation complete on %s. System filesystem: %s.\n"
           "  Remove the live media, then boot this disk %s.\n",
           target.disk.name, size, progress.bios_installed ? "with UEFI or BIOS" : "in UEFI mode");
    if (encrypted) puts("  Unlock the disk with your original account password.");
    printf("  Sign in as %s.\n", login);
    return 0;
cancel:
    install_wipe(&a, sizeof(a));
    puts("\n  Installation cancelled. No disk was changed.");
    return 1;
}
