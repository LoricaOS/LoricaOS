/* Run the real entry points in a temporary directory. No host account,
 * hostname, policy file, or system-wide sync is touched. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>

static int fault(const char *name)
{
    const char *f = getenv("FAULT");
    if (!f || strcmp(name, f)) return 0;
    errno = EIO;
    return 1;
}

static const char *local(const char *path)
{
    assert(!strncmp(path, "/etc/aegis/", 11) && !strstr(path, ".."));
    return path + 11;
}

int install_username_valid(const char *user) { return !strcmp(user, "alice"); }

int install_hash_password(const char *password, char *out, int size)
{
    assert(!strcmp(password, "password") && size >= 5);
    if (fault("hash")) return -1;
    strcpy(out, "hash");
    return 0;
}

int install_write_credentials(const char *user, const char *hash, const char *admin)
{
    assert(!strcmp(user, "alice") && !strcmp(hash, "hash") && !admin);
    FILE *file = fopen("account", "w");
    assert(file && !fclose(file));
    return fault("account") ? -1 : 0;
}

static int mock_unlink(const char *path)
{
    const char *name = local(path);
    if (fault(name)) return -1;
    return unlink(name);
}

static ssize_t mock_write(int fd, const void *buf, size_t n)
{
    if (fd > 2 && fault("write")) return -1;
    if (fd > 2 && fault("short")) return write(fd, buf, 1);
    return write(fd, buf, n);
}

static int mock_close(int fd)
{
    int rc = close(fd);
    return fault("close") ? -1 : rc;
}

#define access(path, mode) (fault("check") ? -1 : access(local(path), mode))
#define open(path, flags, mode) (fault("open") ? -1 : open(local(path), flags, mode))
#define unlink mock_unlink
#define write mock_write
#define close mock_close
#define fsync(fd) (fault("fsync") ? -1 : fsync(fd))
#define sync() ((void)0)
#define rename(src, dst) (fault("rename") ? -1 : rename(local(src), local(dst)))
#define main configure_main
#include "../user/bin/configure/main.c"
#undef main

static char current[65] = "lorica";

static int mock_sethostname(const char *name, size_t len)
{
    assert(len == strlen(name) && len < sizeof current);
    if (fault("denied")) { errno = EPERM; return -1; }
    if (!fault("noop")) memcpy(current, name, len + 1);
    return 0;
}

static int mock_uname(struct utsname *u)
{
    if (fault("uname")) return -1;
    if (fault("unterminated")) memset(u->nodename, 'x', sizeof u->nodename);
    else strcpy(u->nodename, current);
    return 0;
}

#define uname mock_uname
#define sethostname mock_sethostname
#define syscall(nr, name, len) mock_sethostname(name, len)
#define main hostname_main
#include "../user/bin/hostname/main.c"
#undef main

int main(int argc, char **argv)
{
    if (argc == 1) return configure_main();
    return hostname_main(argc - 1, argv + 1);
}
