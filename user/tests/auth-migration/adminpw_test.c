/* Only synthetic records in an anonymous file. Never use host account paths. */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "libinstall.h"

static int partial, live, entered;
int install_live_boot(void) { return live; }
static ssize_t test_pwrite(int fd, const void *buf, size_t n, off_t off)
{
    if (partial) {
        partial = 0;
        n /= 2;
    }
    return pwrite(fd, buf, n, off);
}

int install_admin_enter(const char *target, int *argc, char ***argv, const char *pw)
{
    (void)argc; (void)argv;
    ++entered;
    assert(!strcmp(target, "/bin/adminpw") && !pw);
    return -1;
}
int install_username_valid(const char *s) { (void)s; assert(0); return 0; }
int install_hash_password(const char *s, char *out, int len)
{ (void)s; (void)out; (void)len; assert(0); return -1; }

#define main adminpw_main
#define pwrite test_pwrite
#include "../../bin/adminpw/main.c"
#undef pwrite
#undef main

static void check(const char *original, const char *expected)
{
    FILE *f = tmpfile();
    assert(f && fputs(original, f) >= 0);
    rewind(f);
    assert(replace_login(f, "river", "$6$newhash") == (expected ? 0 : -1));
    rewind(f);
    char result[512] = {0};
    assert(fread(result, 1, sizeof(result), f) == strlen(original));
    assert(!strcmp(result, expected ? expected : original));
    assert(!fclose(f));
}

static void check_input(void)
{
    int input[2], saved = dup(STDIN_FILENO);
    const char lines[] = "abcd\nabcde\nxy\bz\nab";
    char buf[5];
    assert(saved >= 0 && pipe(input) == 0);
    assert(write(input[1], lines, sizeof(lines) - 1) == sizeof(lines) - 1);
    close(input[1]);
    assert(dup2(input[0], STDIN_FILENO) == STDIN_FILENO);
    close(input[0]);
    assert(read_password("", buf, sizeof(buf)) == 4 && !strcmp(buf, "abcd"));
    assert(read_password("", buf, sizeof(buf)) < 0); /* no truncated prefix */
    assert(read_password("", buf, sizeof(buf)) == 2 && !strcmp(buf, "xz"));
    assert(read_password("", buf, sizeof(buf)) < 0); /* EOF without Enter */
    assert(dup2(saved, STDIN_FILENO) == STDIN_FILENO);
    close(saved);
}

int main(void)
{
    char *argv[] = {"adminpw", "--login", "river", NULL};
    char *change[] = {"adminpw", NULL};
    char *reexec[] = {"adminpw", ADMIN_READY_MARKER, NULL};
    live = 1;
    assert(adminpw_main(1, change) == 1 && !entered);
    assert(adminpw_main(2, reexec) == 1 && !entered);
    assert(adminpw_main(3, argv) == 1 && entered == 1);
    live = -1;
    assert(adminpw_main(1, change) == 1 && entered == 1);
    live = 0;
    assert(adminpw_main(1, change) == 1 && entered == 2);
    check_input();
    const char *before = "rivers:!:0\nriver:$6$oldhash:123:0:9::\nsage:$6$oldhash:0\n";
    check(before, "rivers:!:0\nriver:$6$newhash:123:0:9::\nsage:$6$oldhash:0\n");
    partial = 1;
    check(before, NULL);
    assert(!partial);
    check("rivers:$6$oldhash:123\n", NULL);
    check("river:!:123\n", NULL);
    check("river:$6$short:123\n", NULL);
    check("river:$6$oldhash:123", NULL);
    check("river:$6$oldhash:123\nriver:$6$oldhash:124\n", NULL);
    puts("adminpw: authorization, exact account, short write and unrelated records passed");
}
