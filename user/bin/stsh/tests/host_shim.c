/* Host-only authority simulation. Each successful exec starts with a fresh
 * image; old fork images are denied open/read/write/fopen. Real Aegis policy
 * and TTY/session enforcement still require VM validation. */
#include "../stsh.h"
#include <stdarg.h>

static int capless, forks, pipes;

/* A later command or pipeline stage can mask status 124. Record the violation
 * in the case's private directory, independent of redirection and fd limits. */
static void require_authority(void)
{
    if (capless) {
        mkdir(".capless-operation", 0700);
        _exit(124);
    }
}

pid_t test_fork(void)
{
    const char *fail=getenv("STSH_TEST_FORK_FAIL");
    if (fail && ++forks==atoi(fail)) { errno=EAGAIN; return -1; }
    pid_t p=fork();
    if (!p) capless=1;
    return p;
}

int test_pipe(int fd[2])
{
    const char *fail=getenv("STSH_TEST_PIPE_FAIL");
    if (fail && ++pipes==atoi(fail)) { errno=EMFILE; return -1; }
    return pipe(fd);
}

/* The ARM64 guest cannot rely on dup(). Exercise the same path on the host. */
int test_dup(int fd)
{
    (void)fd;
    errno=EBADF;
    return -1;
}

int test_access(const char *path, int mode)
{
    require_authority();
    return access(path,mode);
}

int test_open(const char *path, int flags, ...)
{
    require_authority();
    mode_t mode=0;
    if (flags&O_CREAT) {
        va_list ap; va_start(ap,flags); mode=va_arg(ap,int); va_end(ap);
    }
    return open(path,flags,mode);
}

ssize_t test_write(int fd, const void *buf, size_t n)
{
    require_authority();
    static int interrupted;
    if (getenv("STSH_TEST_WRITE_EINTR") && !interrupted++) { errno=EINTR; return -1; }
    if (getenv("STSH_TEST_WRITE_ZERO")) return 0;
    if (getenv("STSH_TEST_SHORT_WRITE") && n>2) n=2;
    return write(fd,buf,n);
}

ssize_t test_read(int fd, void *buf, size_t n)
{
    require_authority();
    return read(fd,buf,n);
}

FILE *test_fopen(const char *path, const char *mode)
{
    require_authority();
    return fopen(path,mode);
}

int test_dup2(int oldfd, int newfd)
{
    if (capless && getenv("STSH_TEST_DUP2_FAIL")) { errno=EBADF; return -1; }
    return dup2(oldfd,newfd);
}

pid_t test_getpgid(pid_t pid)
{
    if (getenv("STSH_TEST_NO_GROUPS")) { errno=ENOSYS; return -1; }
    return getpgid(pid);
}

int test_setpgid(pid_t pid, pid_t group)
{
    if (getenv("STSH_TEST_NO_GROUPS")) { errno=ENOSYS; return -1; }
    if (capless && getenv("STSH_TEST_SETPGID_FAIL")) { errno=EPERM; return -1; }
    return setpgid(pid,group);
}

#ifdef STSH_HOST
/* Count outstanding shell allocations independently of host allocator caching.
 * Only the shell objects are built with these replacements. */
static int allocations;

static void *track_allocation(void *p)
{
    if (p) allocations++;
    return p;
}

void *test_malloc(size_t n) { return track_allocation(malloc(n)); }
void *test_calloc(size_t n, size_t size) { return track_allocation(calloc(n,size)); }
char *test_strdup(const char *s) { return track_allocation(strdup(s)); }

void test_free(void *p)
{
    if (p) allocations--;
    free(p);
}

/* Exercise caps.c without making any Aegis calls or invoking host login.
 * Keep the fixture sizes independent of the shell's ABI constants. */
static long test_syscall(long number, ...)
{
    require_authority();
    va_list ap;
    va_start(ap, number);
    if (number == 362) {
        long pid = va_arg(ap, long);
        cap_slot_t *slots = (cap_slot_t *)va_arg(ap, long);
        long bytes = va_arg(ap, long);
        va_end(ap);
        if (getenv("STSH_TEST_CHECK_FDS"))
            for (int fd=3; fd<16; fd++)
                if (fcntl(fd,F_GETFD)>=0) _exit(123);
        if (pid) { errno = pid == 1 ? EPERM : ESRCH; return -1; }
        if (bytes != 512) _exit(122);
        const cap_slot_t table[64] = {
            {1,1}, {2,2}, [45] = {13,1}, [62] = {23,2}, [63] = {24,1}
        };
        memcpy(slots, table, sizeof table);
        return 64;
    }
    if (number == 514) {
        const char *path = (const char *)va_arg(ap, long);
        char **argv = (char **)va_arg(ap, long);
        (void)va_arg(ap, long);
        long fd = va_arg(ap, long);
        const cap_slot_t *mask = (const cap_slot_t *)va_arg(ap, long);
        va_end(ap);
        if (strcmp(path, "/bin/probe") || strcmp(argv[0], "probe") ||
            !argv[1] || strcmp(argv[1], "two words") || argv[2] || fd != -1)
            _exit(121);
        int seen = 0;
        for (int i = 0; i < 64; i++) {
            if (!mask[i].kind && !mask[i].rights) continue;
            if (mask[i].kind == 1 && mask[i].rights == 1 && !(seen & 1)) seen |= 1;
            else if (mask[i].kind == 2 && mask[i].rights == 2 && !(seen & 2)) seen |= 2;
            else _exit(120);
        }
        if (seen != 3) _exit(119);
        pid_t child = fork();
        if (!child) _exit(7);
        return child;
    }
    va_end(ap);
    errno = ENOSYS;
    return -1;
}

#define syscall test_syscall
#define caps_builtin real_caps_builtin
#define admin_builtin real_admin_builtin
#include "../caps.c"
#undef syscall
#undef caps_builtin
#undef admin_builtin

int caps_builtin(int n, char **v)
{
    require_authority();
    /* Exercise closed stdio in the shell image. A host program or emulator
     * may reopen a missing standard descriptor during exec. */
    if (n==3 && (!strcmp(v[1],"--close") || !strcmp(v[1],"--closed"))) {
        for (const char *p=v[2]; *p; p++) {
            if (*p<'0' || *p>'2') return 1;
            int fd=*p-'0';
            if (!strcmp(v[1],"--close") && close(fd)<0) return 1;
            if (fcntl(fd,F_GETFD)!=-1 || errno!=EBADF) return 1;
        }
        return 0;
    }
    if (n>1) return real_caps_builtin(n,v);
    puts("fresh-caps");
    return 0;
}
int admin_builtin(int n, char **v) { (void)n;(void)v; return 1; }
#endif

void hist_init(int n) { (void)n; }
void hist_add(const char *s) { (void)s; }
void hist_save(void) {}
int editor_readline(const char *p, char *buf, int n)
{
    (void)p;
    require_authority();
    /* Aegis keeps waitable children even with SIGCHLD ignored. Host kernels
     * auto-reap them, so use their default ignored delivery instead. A real
     * canonical PTY supplies ISIG/Ctrl-C for job-control regression tests. */
    struct sigaction sa;
    memset(&sa,0,sizeof sa); sa.sa_handler=SIG_DFL;
    sigaction(SIGCHLD,&sa,NULL);
#ifdef STSH_HOST
    if (getenv("STSH_TEST_ALLOCATIONS"))
        fprintf(stderr,"[HOST] allocations %d\n",allocations);
#endif
    puts("[HOST] prompt"); fflush(stdout);
    if (!fgets(buf,n,stdin)) return -1;
    size_t len=strlen(buf);
    if (len && buf[len-1]=='\n') buf[--len]='\0';
    return len;
}
