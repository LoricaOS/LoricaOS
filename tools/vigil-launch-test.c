/* Exercise Vigil's launcher and reaper with strict child mocks and host pipes. */
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <signal.h>
#include <sched.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <time.h>
#include <stdio.h>
#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>

static int mock_open(const char *, int, ...);
static ssize_t mock_read(int, void *, size_t);
static int mock_close(int);
static int mock_dup2(int, int);
static int mock_pipe(int [2]);
static int mock_fcntl(int, int, int);
static pid_t mock_fork(void);
static int mock_execv(const char *, char *const []);
static ssize_t mock_write(int, const void *, size_t);
static _Noreturn void mock_exit(int);
static long mock_syscall(long, ...);
static unsigned long now_ms = 100;
static int mock_clock(clockid_t clock, struct timespec *ts)
{
    assert(clock == CLOCK_MONOTONIC);
    ts->tv_sec = now_ms / 1000;
    ts->tv_nsec = (now_ms % 1000) * 1000000;
    return 0;
}

static int boot_pid, yielded_at;
static int mock_yield(void) {
    assert(boot_pid && !yielded_at);
    yielded_at = boot_pid;
    return 0;
}

#define sched_yield mock_yield
#define clock_gettime mock_clock
#define syscall mock_syscall
#define open mock_open
#define read mock_read
#define close mock_close
#define dup2 mock_dup2
#define pipe mock_pipe
#define fcntl mock_fcntl
#define fork mock_fork
#define execv mock_execv
#define write mock_write
#define _exit mock_exit
#define main vigil_program_main
#include "../user/bin/vigil/main.c"
#undef main
#undef sched_yield
#undef clock_gettime
#undef syscall
#undef open
#undef read
#undef close
#undef dup2
#undef pipe
#undef fcntl
#undef fork
#undef execv
#undef write
#undef _exit

static jmp_buf done;
static int in_child, open_fd, fork_result, dup_error, close_error;
static int reader, writer, shell_writer, in_shell, pipe_error, fcntl_error;
static int opens, forks, dups, closes, execs, exit_status;
static char events[32], exec_path[256];
static char error_line[256];
static service_t svc;
static const char *input;
static int reads, shell_writes, write_error;
static unsigned long generation;
static long scope_op, remaining;
static int scope_calls, scope_error, scoped_fork;

static void event(char c)
{
    size_t n = strlen(events);
    assert(n + 1 < sizeof(events));
    events[n] = c;
    events[n + 1] = 0;
}

static int mock_open(const char *path, int flags, ...)
{
    assert(!in_child); /* A strict child must never open, even for diagnostics. */
    if (!strcmp(path, "fixture/run") && flags == O_RDONLY) return open_fd;
    if (strcmp(path, "/dev/null")) return -1; /* Don't create real log files. */
    assert(flags == O_WRONLY); /* fd 1 itself must survive exec. */
    event('o');
    opens++;
    errno = ENOCAP;
    return open_fd;
}

static ssize_t mock_read(int fd, void *buf, size_t len)
{
    assert(!in_child);
    if (svc.policy == POLICY_CONSOLE) {
        assert(fork_result > 0 && fd == reader && len == 1 && ++reads == 1);
        return read(fd, buf, len);
    }
    assert(fd == open_fd);
    if (++reads == 2) { errno = EINTR; return -1; }
    size_t n = strlen(input);
    if (n > 16) n = 16;
    if (n > len) n = len;
    memcpy(buf, input, n);
    input += n;
    return (ssize_t)n;
}

static int mock_close(int fd)
{
    if (in_shell) {
        assert(fd == CONSOLE_SESSION_FD);
        return close(shell_writer);
    }
    if (svc.policy == POLICY_CONSOLE) {
        assert(fd == reader || fd == writer);
        event(fd == reader ? 'r' : 'w');
        if (fork_result == 0) assert(in_child);
        else assert(close(fd) == 0);
    } else {
        assert(fd == open_fd);
        event('c');
    }
    closes++;
    errno = EIO; /* Cleanup must not replace the original fork errno. */
    return close_error == closes ? -1 : 0;
}

static int mock_dup2(int old, int new)
{
    assert(in_child);
    if (svc.policy == POLICY_CONSOLE)
        assert(old == writer && new == CONSOLE_SESSION_FD);
    else
        assert(old == open_fd && new == 1);
    event('d');
    dups++;
    return dup_error ? -1 : new;
}

/* Use synthetic descriptors for the strict child trace, real pipes for
 * parent/reap tests. Never replace the host process's fd 3. */
static int mock_pipe(int fd[2])
{
    assert(!in_child && svc.policy == POLICY_CONSOLE);
    event('p');
    if (pipe_error) return -1;
    if (fork_result == 0) {
        fd[0] = reader;
        fd[1] = writer;
    } else {
        assert(pipe(fd) == 0);
        reader = fd[0];
        writer = fd[1];
    }
    return 0;
}

static int mock_fcntl(int fd, int cmd, int flags)
{
    assert(!in_child && fd == reader);
    if (cmd == fcntl_error) return -1;
    return fork_result == 0 ? 0 : fcntl(fd, cmd, flags);
}

static pid_t mock_fork(void)
{
    assert(!in_child);
    if (boot_pid) return ++boot_pid;
    assert(scoped_fork == (svc.policy == POLICY_CONSOLE || svc.policy == POLICY_GREETER));
    if (svc.policy == POLICY_CONSOLE && fork_result > 0) {
        int flags = fcntl(reader, F_GETFL);
        assert(flags >= 0 && (flags & O_NONBLOCK));
        assert(fcntl(reader, F_GETFD) == FD_CLOEXEC);
        assert(fcntl(writer, F_GETFD) == 0);
        reads = shell_writes = 0;
        shell_writer = dup(writer); /* Stand in for the inherited writer. */
        assert(shell_writer >= 0);
    }
    event('f');
    forks++;
    in_child = fork_result == 0;
    errno = EAGAIN;
    return fork_result;
}

static long mock_syscall(long number, ...)
{
    assert(number == SYS_LOGIN_SCOPE && !in_child);
    va_list args;
    va_start(args, number);
    scope_op = va_arg(args, long);
    unsigned long id = va_arg(args, unsigned long);
    va_end(args);
    scope_calls++;
    if (scope_error) { errno = scope_error; return -1; }
    if (scope_op == SCOPE_FORK) {
        assert(!id && !svc.scope);
        scoped_fork = 1;
        pid_t pid = mock_fork();
        scoped_fork = 0;
        return pid <= 0 ? pid : (long)(++generation << 32) | pid;
    }
    assert(scope_op == SCOPE_TERM || scope_op == SCOPE_KILL);
    assert(id && id == generation && id == svc.scope);
    return remaining;
}

static int mock_execv(const char *path, char *const argv[])
{
    assert(in_child);
    if (svc.policy == POLICY_CONSOLE) {
        assert(!strcmp(path, "/bin/login"));
        assert(argv[1] && !strcmp(argv[1], CONSOLE_SESSION_ARG) && !argv[2]);
    } else if (svc.policy == POLICY_GREETER) {
        assert(!strcmp(path, "/bin/bastion"));
        assert(argv[1] && !strcmp(argv[1], svc.launched ? "--manual" : "--boot") && !argv[2]);
    } else {
        assert(dups == (open_fd >= 0 && opens != 0));
        if (svc.run_cmd[0] == '/') assert(!argv[1]);
    }
    assert(argv[0] && strcmp(argv[0], path) == 0);
    event('e');
    execs++;
    strcpy(exec_path, path);
    /* Return failure: the child must _exit without write/open/stdio repair. */
    errno = ENOENT;
    return -1;
}

static ssize_t mock_write(int fd, const void *buf, size_t len)
{
    assert(!in_child);
    if (in_shell) {
        assert(fd == CONSOLE_SESSION_FD && len == 1 && ++shell_writes == 1);
        assert(*(const char *)buf == CONSOLE_SESSION_READY);
        if (write_error) { errno = EIO; return -1; }
        return write(shell_writer, buf, len);
    }
    assert(fd == STDOUT_FILENO || fd == STDERR_FILENO);
    if (fd == 2 && len && len < sizeof(error_line) &&
        ((const char *)buf)[len - 1] == '\n') {
        memcpy(error_line, buf, len);
        error_line[len] = 0;
    }
    return (ssize_t)len;
}

static _Noreturn void mock_exit(int status)
{
    assert(in_child);
    exit_status = status;
    longjmp(done, 1);
}

static void reset(const char *cmd, int quiet, int fd, int pid)
{
    memset(&svc, 0, sizeof(svc));
    strcpy(svc.name, "test");
    strcpy(svc.run_cmd, cmd);
    svc.pid = -1;
    svc.session_fd = -1;
    svc.active = 1;
    svc.max_restarts = 2;
    s_quiet = quiet;
    s_error_count = reads = 0;
    reader = writer = shell_writer = -1;
    in_shell = pipe_error = fcntl_error = write_error = 0;
    scope_calls = scope_error = scoped_fork = 0;
    remaining = scope_op = 0;
    in_child = dup_error = close_error = 0;
    opens = forks = dups = closes = execs = exit_status = 0;
    events[0] = exec_path[0] = 0;
    error_line[0] = 0;
    open_fd = fd;
    fork_result = pid;
}

static void launch(void)
{
    if (!setjmp(done)) start_service(&svc);
}

static void reset_console(int pid)
{
    reset("/bin/login", 1, -1, pid);
    svc.policy = POLICY_CONSOLE;
}

static void assert_closed(int fd)
{
    assert(fd >= 0 && fcntl(fd, F_GETFD) == -1 && errno == EBADF);
}

static void assert_fork_error(void)
{
    char expected[64];
    snprintf(expected, sizeof(expected), "fork failed (errno=%d)", EAGAIN);
    assert(strstr(error_line, expected));
}

static void test_console_launch(void)
{
    /* After fork: close reader, optionally dup/close writer, exec login. */
    static const struct {
        int rd, wr, fail_dup, fail_close;
        const char *trace;
    } children[] = {
        {3, 4, 0, 0, "pfrdwe"},
        {0, 3, 0, 0, "pfre"},
        {3, 4, 0, 1, "pfr"},
        {3, 4, 1, 0, "pfrd"},
        {3, 4, 0, 2, "pfrdw"},
    };
    for (size_t i = 0; i < sizeof(children)/sizeof(children[0]); i++) {
        reset_console(0);
        reader = children[i].rd;
        writer = children[i].wr;
        dup_error = children[i].fail_dup;
        close_error = children[i].fail_close;
        launch();
        assert(!strcmp(events, children[i].trace) && exit_status == 127);
    }

    reset_console(42);
    pipe_error = 1;
    launch();
    assert(!forks && !closes && svc.pid == -1 && svc.session_fd == -1 && s_error_count == 1);

    const int failures[] = {F_SETFD, F_SETFL, 0}; /* 0: fail at fork instead */
    for (size_t i = 0; i < sizeof(failures)/sizeof(failures[0]); i++) {
        reset_console(failures[i] ? 42 : -1);
        fcntl_error = failures[i];
        launch();
        assert(svc.pid == -1 && svc.session_fd == -1 && s_error_count == 1);
        assert(forks == (fork_result < 0));
        if (forks) assert_fork_error();
        assert_closed(reader);
        assert_closed(writer);
    }
}

static int notify_shell(char *name, char *arg)
{
    char *argv[] = {name, arg, NULL};
    in_shell = 1;
    int rc = console_session_ready(2, argv);
    in_shell = 0;
    return rc;
}

static void begin_attempt(int ready)
{
    if (svc.next_start) {
        int attempts = forks;
        svc.next_start = ULONG_MAX;
        launch();
        assert(forks == attempts); /* supervisor wakeup before the retry deadline */
        svc.next_start = 0;
    }
    launch();
    assert(svc.pid == 42);
    if (svc.policy != POLICY_CONSOLE) {
        assert(!ready && svc.session_fd == -1);
        return;
    }
    assert(svc.session_fd == reader);
    assert_closed(writer);
    if (ready)
        assert(notify_shell("-sh", CONSOLE_SESSION_ARG) == 0 && shell_writes == 1);
    else
        assert(close(shell_writer) == 0);
    assert_closed(shell_writer);
}

static void reap(int status)
{
    s_status_dirty = 0;
    service_exited(&svc, status);
    if (drain_session(&svc)) {
        now_ms += 250;
        assert(!drain_session(&svc));
    }
    assert(s_status_dirty && svc.pid == -1 && !svc.expected_stop);
    assert(svc.session_fd == -1 && !console_ready(&svc));
    if (svc.policy == POLICY_CONSOLE) assert_closed(reader);
}

static void test_notification(void)
{
    reset_console(42);
    launch();
    assert(notify_shell("sh", CONSOLE_SESSION_ARG) == 0);
    assert(notify_shell("-sh", "-c") == 0);
    assert(!shell_writes);
    assert(!console_ready(&svc)); /* No byte and a live writer: don't wait for EOF. */
    assert(close(shell_writer) == 0);
    assert_closed(reader);

    reset_console(42);
    launch();
    write_error = 1;
    assert(notify_shell("-sh", CONSOLE_SESSION_ARG) == -1);
    assert_closed(shell_writer);
    assert(!console_ready(&svc));
    assert_closed(reader);

    reset_console(42);
    launch();
    assert(write(shell_writer, "?R", 2) == 2);
    assert(close(shell_writer) == 0);
    assert(!console_ready(&svc) && !console_ready(&svc));
    assert_closed(reader);

    reset_console(42);
    begin_attempt(1);
    assert(console_ready(&svc) && !console_ready(&svc));
    assert_closed(reader);
}

static void test_retries(void)
{
    /* An established shell may return its last command's status, even
     * when no more retries would be allowed for a failed launch. */
    for (int code = 0; code <= 1; code++) {
        reset_console(42);
        svc.retries = svc.restarts = svc.max_restarts;
        begin_attempt(1);
        reap(code << 8);
        assert(svc.active && !svc.retries && svc.restarts == svc.max_restarts + 1);
        assert(!s_error_count && !svc.last_error[0]);
        begin_attempt(0); /* Same PID, new pipe: old readiness must not carry over. */
        reap(0);
        assert(svc.active && svc.retries == 1 && s_error_count == 1);
    }

    static const struct {
        policy_t policy;
        int ready, status;
        const char *error;
    } loops[] = {
        {POLICY_CONSOLE, 0, 0, "not established (status 0)"},
        {POLICY_CONSOLE, 0, 127 << 8, "not established (status 127)"},
        {POLICY_CONSOLE, 1, SIGTERM, "terminated by signal"},
        {POLICY_RESPAWN, 0, 0, NULL},
    };
    for (size_t i = 0; i < sizeof(loops)/sizeof(loops[0]); i++) {
        if (loops[i].policy == POLICY_CONSOLE) reset_console(42);
        else reset("/bin/service", 0, -1, 42);
        for (int attempt = 1; attempt <= svc.max_restarts + 1; attempt++) {
            begin_attempt(loops[i].ready);
            reap(loops[i].status);
            if (attempt <= svc.max_restarts)
                assert(svc.active && svc.retries == attempt);
            else
                assert(!svc.active && svc.retries == svc.max_restarts);
            assert(svc.restarts == svc.retries);
            assert(s_error_count == (loops[i].error ? attempt : 0));
            if (loops[i].error) assert(strstr(svc.last_error, loops[i].error));
        }
        assert(svc.outcome && !strcmp(svc.outcome, "Exhausted"));
    }
}

static void test_expected_and_oneshot(void)
{
    for (int restart = 0; restart <= 1; restart++) {
        reset_console(42);
        begin_attempt(0);
        svc.expected_stop = 1;
        svc.active = restart; /* State left by a manual stop vs restart. */
        reap(SIGTERM);
        assert(svc.active == restart && !svc.retries && !svc.restarts && !s_error_count);
    }
    for (int failed = 0; failed <= 1; failed++) {
        reset("/bin/service", 0, -1, 42);
        svc.policy = POLICY_ONESHOT;
        begin_attempt(0);
        svc.expected_stop = 1; /* Manual restart must not complete a one-shot. */
        reap(SIGTERM);
        assert(svc.active && !svc.outcome && !s_error_count);
        begin_attempt(0);
        reap(failed << 8);
        assert(!svc.active && !svc.retries && !svc.restarts && s_error_count == failed);
        assert(svc.outcome && !strcmp(svc.outcome, failed ? "Failed" : "Completed"));
    }
}

static void test_policies(void)
{
    static const struct {
        const char *run, *policy;
        policy_t kind;
        int limit;
    } cases[] = {
        {"/bin/daemon", "respawn", POLICY_RESPAWN, 5},
        {"/bin/daemon", "oneshot\n", POLICY_ONESHOT, 5},
        {"/bin/login", "console\nmax_restarts=0", POLICY_CONSOLE, 0},
        {"/bin/bastion", "greeter\r\nmax_restarts=5", POLICY_GREETER, 5},
        {"/bin/daemon", "console", 0, -1},
        {"/bin/daemon", "greeter", 0, -1},
        {"/bin/login", "", 0, -1},
        {"/bin/bastion", "respawn", 0, -1},
        {"/bin/login", "oneshot", 0, -1},
        {"/bin/login", "console\nmax_restarts=-1", 0, -1},
        {"/bin/login", "console\nmax_restarts=5abc", 0, -1},
        {"/bin/login", "console\nmax_restarts=9999999999999999999999", 0, -1},
    };
    for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
        char policy[128];
        strcpy(policy, cases[i].policy);
        reset(cases[i].run, 0, -1, 42);
        int rc = parse_policy(&svc, policy);
        if (cases[i].limit < 0) assert(rc == -1);
        else assert(!rc && svc.policy == cases[i].kind && svc.max_restarts == cases[i].limit);
    }
}

static void test_launch_budget(void)
{
    reset_console(-1);
    for (int attempt = 0; attempt < 3; ++attempt) {
        svc.next_start = 0;
        launch();
        assert(svc.pid < 0 && svc.session_fd < 0 && (!svc.active || svc.next_start));
        assert(svc.active == (attempt < 2));
    }
    assert(svc.retries == 2 && !strcmp(svc.outcome, "Exhausted"));
    svc.next_start = 0;
    launch();
    assert(forks == 3 && s_error_count == 3);

    for (int manual = 0; manual <= 1; ++manual) {
        reset("/bin/bastion", 1, -1, 0);
        svc.policy = POLICY_GREETER;
        svc.launched = manual;
        launch();
        assert(!strcmp(events, "fe") && exit_status == 127);
    }
    reset("/bin/bastion", 1, -1, 42);
    svc.policy = POLICY_GREETER;
    for (int i = 0; i < 4; ++i) {
        begin_attempt(0);
        reap(0);
        assert(svc.launched && svc.active && !svc.retries);
    }
    begin_attempt(0);
    reap(1 << 8);
    assert(svc.active && svc.retries == 1 && s_error_count == 1);
}

static void test_scope(void)
{
    reset_console(42);
    scope_error = ENOSYS;
    launch();
    assert(!forks && scope_calls == 1 && !svc.scope && svc.pid < 0);
    assert(svc.retries == 1 && strstr(error_line, "login scope fork failed"));
    assert_closed(reader);
    assert_closed(writer);

    reset_console(42);
    begin_attempt(1);
    unsigned long first = svc.scope;
    assert(first && !drain_session(&svc) && scope_calls == 1);
    remaining = 2;
    service_exited(&svc, 0);
    assert(drain_session(&svc) && scope_op == SCOPE_TERM);
    now_ms += SCOPE_KILL_MS - 1;
    assert(drain_session(&svc) && scope_op == SCOPE_TERM);
    launch();
    assert(forks == 1 && !svc.restarts);
    now_ms++;
    assert(drain_session(&svc) && scope_op == SCOPE_KILL);
    remaining = 1; /* Includes a zombie which PID 1 hasn't collected yet. */
    now_ms += SCOPE_LIMIT_MS - SCOPE_KILL_MS;
    assert(!drain_session(&svc) && svc.scope_failed && s_error_count == 1);
    svc.active = 1; svc.next_start = 0; /* administrative restart */
    launch();
    assert(forks == 1 && svc.scope == first);
    assert(!drain_session(&svc) && scope_op == SCOPE_KILL && s_error_count == 1);
    remaining = 0;
    assert(!drain_session(&svc) && !svc.scope && svc.retries == 1);
    begin_attempt(1);
    assert(svc.scope != first); /* Same PID, distinct lifetime. */
    reap(0);

    reset("/bin/bastion", 1, -1, 42);
    svc.policy = POLICY_GREETER;
    begin_attempt(0);
    service_exited(&svc, GREETER_DRAIN << 8);
    remaining = 1;
    assert(drain_session(&svc) && !svc.restarts && !s_error_count);
    remaining = 0;
    assert(!drain_session(&svc) && svc.restarts == 1 && !svc.retries && !s_error_count);
    begin_attempt(0);
    svc.expected_stop = 1;
    assert(drain_session(&svc));
    now_ms += 500;
    scope_error = EPERM;
    assert(!drain_session(&svc) && svc.scope_failed && svc.scope);
    service_exited(&svc, SIGTERM);
    launch();
    assert(forks == 2 && s_error_count == 1 && svc.scope);
    scope_error = 0;
    assert(!drain_session(&svc) && !svc.scope && scope_op == SCOPE_KILL);
}

static void test_backoff(void)
{
    reset("/bin/service", 0, -1, 42);
    svc.max_restarts = 5;
    launch();
    const unsigned delays[] = {1000, 2000, 4000, 8000, 8000};
    for (int i = 0; i < 5; i++) {
        now_ms += STABLE_RUN_MS - 1;
        reap(1 << 8);
        assert(svc.next_start == now_ms + delays[i]);
        now_ms = svc.next_start - 1;
        launch();
        assert(forks == i + 1 && svc.pid == -1);
        now_ms++;
        launch();
        assert(svc.pid == 42 && svc.started == now_ms && forks == i + 2);
    }
    now_ms += STABLE_RUN_MS;
    reap(1 << 8);
    assert(svc.retries == 1 && svc.restarts == 6 && svc.next_start == now_ms + 1000);
    now_ms += STABLE_RUN_MS;
    fork_result = -1;
    launch();
    assert(svc.retries == 2 && svc.next_start == now_ms + 2000);
    s_got_term = 1;
    now_ms = svc.next_start;
    launch();
    assert(forks == 7);
    s_got_term = 0;
    reset_console(42);
    svc.retries = svc.max_restarts;
    begin_attempt(0);
    now_ms += STABLE_RUN_MS;
    reap(0);
    assert(!svc.active && !strcmp(svc.outcome,"Exhausted"));
}

static void test_boot_order(void)
{
    for (int i = 0; i < 3; i++) {
        reset("/bin/daemon", 0, -1, 0);
        strcpy(s_boot_mode, i == 1 ? "text" : "graphical");
        s_nsvc = 4;
        for (int n = 0; n < s_nsvc; n++) s_svcs[n] = svc;
        strcpy(s_svcs[1].cmdline_tok, "test_only");
        strcpy(s_svcs[3].run_cmd, "/bin/bastion");
        strcpy(s_svcs[3].mode, "graphical");
        s_svcs[3].policy = POLICY_GREETER;
        boot_pid = 100;
        yielded_at = 0;
        if (i == 2) scope_error = EAGAIN;
        start_boot_services();
        assert(!s_svcs[1].active && s_svcs[1].pid < 0);
        assert(scope_calls == (i != 1));
        if (!i) {
            assert(s_svcs[3].pid == 101 && s_svcs[3].scope && yielded_at == 101);
            assert(s_svcs[0].pid == 102 && s_svcs[2].pid == 103 && boot_pid == 103);
        } else {
            assert(!yielded_at && s_svcs[3].pid < 0);
            assert(s_svcs[0].pid == 101 && s_svcs[2].pid == 102 && boot_pid == 102);
            if (i == 1) assert(!s_svcs[3].active);
            else assert(s_svcs[3].active && s_svcs[3].retries == 1 &&
                        s_svcs[3].next_start == now_ms + 1000);
        }
    }
    boot_pid = 0;
    strcpy(s_boot_mode, "text");
    s_nsvc = 0;
}

int main(void)
{
    test_boot_order();
    test_scope();
    test_backoff();
    reset("/bin/service", 1, 7, 42);
    input = "/bin/citadel-dock\n";
    assert(read_file("fixture/run", svc.run_cmd, sizeof(svc.run_cmd)) == 17);
    assert(!strcmp(svc.run_cmd, "/bin/citadel-dock") && reads == 4 && closes == 1);

    reset("/bin/service", 1, 7, 42);
    launch();
    assert(!strcmp(events, "ofc") && svc.pid == 42);

    reset("/bin/service", 1, 7, -1);
    launch();
    assert(!strcmp(events, "ofc") && svc.pid == -1);
    assert_fork_error();

    reset("/bin/service", 1, -1, 42);
    launch();
    assert(!strcmp(events, "o") && forks == 0 && svc.pid == -1);

    for (int fd = 0; fd <= 7; fd++) {
        reset("/bin/service", 1, fd, 42);
        launch();
        assert(!strcmp(events, "ofc") && svc.pid == 42);

        reset("/bin/service", 1, fd, 0);
        launch();
        assert(!strcmp(events, fd == 1 ? "ofde" : "ofdce"));
        assert(execs == 1 && exit_status == 127);
        assert(!strcmp(exec_path, "/bin/service"));
    }

    reset("/bin/service", 1, 7, 0);
    dup_error = 1;
    launch();
    assert(!strcmp(events, "ofd") && !execs && exit_status == 127);

    reset("/bin/service", 1, 7, 0);
    close_error = 1;
    launch();
    assert(!strcmp(events, "ofdc") && !execs && exit_status == 127);

    const char *interactive[] = { "/bin/login", "/bin/bastion" };
    for (unsigned i = 0; i < sizeof(interactive)/sizeof(interactive[0]); i++) {
        reset(interactive[i], 1, -1, 0);
        launch();
        assert(!strcmp(events, "fe") && !opens && !dups);
    }
    reset("/bin/service", 0, -1, 0);
    launch();
    assert(!strcmp(events, "fe") && !opens);

    reset("echo service", 1, 7, 0);
    launch();
    assert(!strcmp(events, "ofdce") && !strcmp(exec_path, "/bin/sh"));

    test_console_launch();
    test_notification();
    test_retries();
    test_expected_and_oneshot();
    test_policies();
    test_launch_budget();
    puts("vigil launch: PASS (boot order, strict child, fd cleanup, console readiness, retry policies)");
    return 0;
}
