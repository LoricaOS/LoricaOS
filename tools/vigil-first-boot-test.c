/* Exercise PID 1's setup decisions in a private working directory. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int fail_fork, interrupted;

static const char *local(const char *path)
{
    assert(path[0] == '/' && path[1] != '/' && !strstr(path, ".."));
    return path + 1;
}

static pid_t test_wait(pid_t pid, int *st, int flags)
{
    if (interrupted) { interrupted = 0; errno = EINTR; return -1; }
    return waitpid(pid, st, flags);
}

#define access(p,m) access(local(p), m)
#define fork() (fail_fork ? -1 : fork())
#define execv(p,args) execv(local(p), args)
#define waitpid test_wait
#define main vigil_main
#include "../user/bin/vigil/main.c"
#undef main
#undef access

static void script(const char *body)
{
    FILE *f = fopen("bin/configure", "w");
    assert(f && fprintf(f, "#!/bin/sh\n%s\n", body) > 0 && !fclose(f));
    assert(!chmod("bin/configure", 0700));
}

int main(void)
{
    assert(!mkdir("bin", 0700));
    assert(!mkdir("etc", 0700) && !mkdir("etc/aegis", 0700));
    assert(run_first_boot_setup() && access("etc/aegis/configured", F_OK));
    assert(!close(creat("etc/aegis/configured", 0644)));
    script("exit 7");
    assert(!run_first_boot_setup()); /* already configured */
    assert(!unlink("etc/aegis/configured"));

    assert(!chmod("bin/configure", 0600));
    assert(run_first_boot_setup() && access("etc/aegis/configured", F_OK));
    script("exit 0");
    assert(run_first_boot_setup() && !access("bin/configure", F_OK));
    script("kill -TERM $$");
    assert(run_first_boot_setup() && !access("bin/configure", F_OK));
    script("echo 1 >etc/aegis/configured; exit 7");
    assert(run_first_boot_setup() && !access("bin/configure", F_OK));
    assert(!unlink("etc/aegis/configured"));
    script("echo 1 >etc/aegis/configured");
    fail_fork = 1;
    assert(run_first_boot_setup() && access("etc/aegis/configured", F_OK));
    fail_fork = 0;
    interrupted = 1;
    assert(!run_first_boot_setup() && !interrupted);
    assert(!access("etc/aegis/configured", F_OK));
    assert(!run_first_boot_setup());

    assert(!close(creat("bin/installer", 0700)));
    assert(!close(creat("etc/aegis/autologin", 0600)));
    assert(!check_installed_image(1));
    assert(check_installed_image(0));
    assert(!unlink("bin/installer"));
    assert(!check_installed_image(0) && !access("etc/aegis/autologin", F_OK));
    puts("Vigil first boot, retry and installed image checks PASS");
}
