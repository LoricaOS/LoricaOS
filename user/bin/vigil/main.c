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
#include <limits.h>
#include "../../lib/console_session.h"

/* Base skeleton + desktop overlay already total ~18 service dirs; 16 silently
 * dropped the overflow (readdir-last services never started). */
#define VIGIL_MAX_SERVICES  32
#define VIGIL_CMD_PATH      "/run/vigil.cmd"
#define VIGIL_SERVICES_DIR  "/etc/vigil/services"
#define VIGIL_PID_PATH      "/run/vigil.pid"
#ifndef VIGIL_STATUS
#define VIGIL_STATUS        "/run/vigil.status"
#endif
#ifndef VIGIL_ERROR_LOG
#define VIGIL_ERROR_LOG     "/run/vigil-errors.log"
#endif
#ifndef VIGIL_LOG_DIR
#define VIGIL_LOG_DIR       "/var/log"
#endif
#define VIGIL_LOG           VIGIL_LOG_DIR "/vigil.log"
#define VIGIL_PREVIOUS_LOG  VIGIL_LOG_DIR "/vigil.previous.log"
#define VIGIL_LOG_MAX       (64 * 1024)
#define VIGIL_ERROR_MAX     128
#define STABLE_RUN_MS       60000UL
#define MAX_BACKOFF_MS      8000UL

/* Aegis kernel/include/login_scope.h. Only the two interactive policies
 * use this ABI. Never fall back to an unscoped login on failure. */
enum { SYS_LOGIN_SCOPE = 523, SCOPE_FORK = 1, SCOPE_TERM = 2, SCOPE_KILL = 3 };
/* Bastion verified a reviewed logout but needs PID 1's final drain. */
#define GREETER_DRAIN 124
/* Bastion owns at most 2.5 s (including Lumen's direct waits). Reserve
 * the rest of the five-second budget for escalation, waits and scheduling. */
#define SCOPE_KILL_MS 1000UL
#define SCOPE_LIMIT_MS 2000UL
#define SHUTDOWN_LIMIT_MS 5000UL

typedef enum { POLICY_RESPAWN, POLICY_ONESHOT, POLICY_CONSOLE, POLICY_GREETER } policy_t;

typedef struct {
    char     name[64];
    char     run_cmd[256];
    char     mode[16];         /* "graphical", "text", or "" (always) */
    char     cmdline_tok[48];  /* optional: start only if this token is on the
                                * kernel cmdline (test/diagnostic services) */
    policy_t policy;
    int      max_restarts;
    pid_t    pid;
    int      restarts;         /* Diagnostic count, not the failure budget. */
    int      retries;          /* Consecutive automatic retries, not lifetime restarts. */
    int      session_fd;       /* Read end for this console launch only; -1 otherwise. */
    unsigned long scope;       /* Boot-unique generation, retained through the last reap. */
    unsigned long draining_since;
    int      scope_failed;
    int      session_status;   /* Root wait result, not evidence of an empty scope. */
    int      launched;         /* Boot autologin must not repeat on manual restart. */
    unsigned long started, next_start; /* Monotonic ms; never sleep in a transition. */
    int      active;
    int      expected_stop;
    const char *outcome;       /* inactive state; NULL if excluded at boot */
    char     last_error[80];
} service_t;

static service_t s_svcs[VIGIL_MAX_SERVICES];
static int       s_nsvc = 0;
static volatile int s_got_usr1  = 0;
/* The first requested action wins, including while final I/O is retried. */
static volatile sig_atomic_t s_got_term;
static char s_boot_mode[16] = "text"; /* default to text if no cmdline */
static char s_cmdline[256]  = "";     /* kernel cmdline (for service gating) */
static int  s_quiet = 0;             /* 1 = suppress startup messages */
static char s_boot_id[33];
static int  s_error_count = 0;
static int  s_status_dirty = 1;

struct linux_dirent64 {
    unsigned long long d_ino;
    long long          d_off;
    unsigned short     d_reclen;
    unsigned char      d_type;
    char               d_name[256];
};

/* Milliseconds since the monotonic clock started (~kernel boot), so vigil's
 * timeline chains directly onto the kernel's [BOOT] number. */
static unsigned long
prof_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (unsigned long)ts.tv_sec * 1000UL + (unsigned long)(ts.tv_nsec / 1000000L);
}

static int write_all(int fd, const char *buf, size_t len);

static void
vigil_log(const char *msg)
{
    if (s_quiet) return;
    /* One console write per line, including the longest service filename. */
    char line[320];
    int n = snprintf(line, sizeof(line), "[%lu ms] vigil: %s\n", prof_ms(), msg);
    if (n > 0 && (size_t)n < sizeof(line)) write_all(1, line, (size_t)n);
}

/* prof_mark — a boot-profiling milestone that prints even under `quiet`, so a
 * production graphical boot can still be timed. Tagged [PROF] for grepping. */
static void
prof_mark(const char *phase)
{
    char b[96];
    int n = snprintf(b, sizeof(b), "[PROF] %lu ms %s\n", prof_ms(), phase);
    if (n > 0 && (size_t)n < sizeof(b)) write_all(1, b, (size_t)n);
}

static void handle_usr1(int sig) { (void)sig; s_got_usr1 = 1; }
static void handle_term(int sig) { if (!s_got_term) s_got_term = sig; }
/* No-op SIGCHLD handler: its only job is to interrupt the supervisor's 1 s
 * nanosleep (EINTR) so a crashed service is reaped + respawned immediately
 * instead of up to a second late (SIG_DFL never interrupts the sleep). */
static void handle_chld(int sig) { (void)sig; }

static int
read_file(const char *path, char *buf, int bufsz)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    /* A read can stop at a user page boundary, even for a short service
     * path. Never treat a partial command as the executable's name. */
    int n = 0;
    while (n < bufsz - 1) {
        ssize_t got = read(fd, buf + n, (size_t)(bufsz - 1 - n));
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) {
            close(fd);
            buf[0] = '\0';
            return -1;
        }
        if (!got) break;
        n += (int)got;
    }
    close(fd);
    buf[n] = '\0';
    while (n > 0 && (buf[n-1] == '\n' || buf[n-1] == '\r' || buf[n-1] == ' '))
        buf[--n] = '\0';
    return n;
}

static int
write_all(int fd, const char *buf, size_t len)
{
    while (len > 0) {
        ssize_t n = write(fd, buf, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        buf += n;
        len -= (size_t)n;
    }
    return 0;
}

/* Read-only diagnostics, not a control channel. Publish complete snapshots
 * on state changes only. Never include the service command or environment. */
static void
publish_status(void)
{
    if (!s_status_dirty) return;
    int fd = open(VIGIL_STATUS ".new", O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return;
    int ok = 1;
    for (int i = 0; i < s_nsvc; i++) {
        const service_t *s = &s_svcs[i];
        if (!s->active && !s->outcome && s->pid <= 0) continue;
        if (strpbrk(s->name, "\t\r\n")) continue;
        const char *state = s->scope_failed ? "Failed" :
                            s->expected_stop || (s->scope && s->pid <= 0) ? "Stopping" :
                            s->pid > 0 ? "Running" :
                            s->active ? "Retrying" : s->outcome;
        char row[224];
        int n = snprintf(row, sizeof(row), "%s\t%s\t%d\t%d\t%s\n",
                         s->name, state, s->pid > 0 ? (int)s->pid : 0,
                         s->restarts, s->last_error[0] ? s->last_error : "-");
        if (n < 0 || (size_t)n >= sizeof(row) || write_all(fd, row, (size_t)n)) {
            ok = 0;
            break;
        }
    }
    if (close(fd) || !ok || rename(VIGIL_STATUS ".new", VIGIL_STATUS)) {
        unlink(VIGIL_STATUS ".new");
        return;
    }
    s_status_dirty = 0;
}

static void
persistent_log(const char *level, const char *subject, const char *detail)
{
    char line[512];
    int n = snprintf(line, sizeof(line), "boot=%s ms=%lu level=%s %s: %s\n",
                     s_boot_id[0] ? s_boot_id : "unknown", prof_ms(), level,
                     subject ? subject : "vigil", detail ? detail : "");
    if (n <= 0) return;
    if (n >= (int)sizeof(line)) n = (int)sizeof(line) - 1;

    int fd = open(VIGIL_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size + n <= VIGIL_LOG_MAX)
        write_all(fd, line, (size_t)n);
    close(fd);
}

typedef struct {
    int exists;
    int prepared;
    int errors;
    char boot_id[33];
} previous_boot_t;

static previous_boot_t
read_previous_boot(void)
{
    previous_boot_t p;
    memset(&p, 0, sizeof(p));
    FILE *f = fopen(VIGIL_PREVIOUS_LOG, "r");
    if (!f) return p;
    p.exists = 1;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        if (!p.boot_id[0] && strncmp(line, "boot=", 5) == 0) {
            size_t n = strcspn(line + 5, " \r\n");
            if (n > 32) n = 32;
            memcpy(p.boot_id, line + 5, n);
            p.boot_id[n] = '\0';
        }
        /* The last power attempt wins. "prepared" records a completed
         * userspace drain and sync, not the result of a nonreturning
         * kernel call. Retain compatibility with older logs. */
        if (strstr(line, " vigil: start mode=") || strstr(line, " vigil: end="))
            p.prepared = strstr(line, " vigil: end=clean\n") ||
                         strstr(line, " vigil: end=prepared\n");
        if (strstr(line, "level=error") || strstr(line, "level=panic"))
            p.errors++;
    }
    fclose(f);
    return p;
}

static void
make_boot_id(void)
{
    unsigned char raw[16];
    int random_fd = open("/dev/urandom", O_RDONLY);
    ssize_t n = random_fd >= 0 ? read(random_fd, raw, sizeof(raw)) : -1;
    if (random_fd >= 0) close(random_fd);
    if (n != (ssize_t)sizeof(raw)) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        unsigned long x = (unsigned long)ts.tv_nsec ^
                          (unsigned long)ts.tv_sec ^ (unsigned long)getpid();
        for (size_t i = 0; i < sizeof(raw); i++) {
            x = x * 1103515245UL + 12345UL;
            raw[i] = (unsigned char)(x >> 16);
        }
    }
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(raw); i++) {
        s_boot_id[i * 2] = hex[raw[i] >> 4];
        s_boot_id[i * 2 + 1] = hex[raw[i] & 15];
    }
    s_boot_id[32] = '\0';
}

static void
log_kernel_summary(void)
{
    char buf[4096];
    int n = read_file("/proc/dmesg", buf, sizeof(buf));
    if (n <= 0) return;

    const char *kind = NULL;
    const char *hit = strstr(buf, "[PANIC]");
    if (hit) kind = "panic";
    if (!hit) {
        hit = strstr(buf, "[ASSERT] FAIL");
        if (hit) kind = "panic";
    }
    if (!hit) {
        hit = strstr(buf, "not cleanly unmounted");
        if (hit) kind = "warning";
    }
    if (!hit) return;

    const char *start = hit;
    while (start > buf && start[-1] != '\n') start--;
    size_t len = strcspn(start, "\r\n");
    char summary[256];
    if (len >= sizeof(summary)) len = sizeof(summary) - 1;
    memcpy(summary, start, len);
    summary[len] = '\0';
    persistent_log(kind, "kernel", summary);

    char line[320];
    int out = snprintf(line, sizeof(line), "Kernel: %s\n", summary);
    int fd = open(VIGIL_ERROR_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        if (out > 0) write_all(fd, line, (size_t)out);
        close(fd);
    }
}

static void
diagnostics_init(void)
{
    mkdir("/var", 0755);
    mkdir(VIGIL_LOG_DIR, 0755);

    struct stat st;
    int fresh_log = 1;
    if (stat(VIGIL_LOG, &st) == 0 &&
        rename(VIGIL_LOG, VIGIL_PREVIOUS_LOG) != 0) {
        static const char msg[] = "[VIGIL-ERROR] cannot rotate persistent log\n";
        write_all(2, msg, sizeof(msg) - 1);
        fresh_log = 0;  /* preserve the old log instead of truncating it */
    }

    make_boot_id();
    int fd = open(VIGIL_LOG, O_WRONLY | O_CREAT |
                  (fresh_log ? O_TRUNC : O_APPEND), 0644);
    if (fd >= 0) close(fd);
    unlink(VIGIL_ERROR_LOG);
    char start[48];
    snprintf(start, sizeof(start), "start mode=%s", s_boot_mode);
    persistent_log("info", "vigil", start);
    log_kernel_summary();

    previous_boot_t prev = read_previous_boot();
    if (!prev.exists || (prev.prepared && prev.errors == 0)) return;

    char line[256];
    int n = 0;
    if (!prev.prepared)
        n = snprintf(line, sizeof(line),
                     "Previous boot %.32s ended uncleanly (panic, reset, or power loss); see %s\n",
                     prev.boot_id[0] ? prev.boot_id : "unknown", VIGIL_PREVIOUS_LOG);
    else
        n = snprintf(line, sizeof(line),
                     "Previous boot %.32s recorded %d error(s); see %s\n",
                     prev.boot_id[0] ? prev.boot_id : "unknown", prev.errors,
                     VIGIL_PREVIOUS_LOG);
    fd = open(VIGIL_ERROR_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        if (n > 0) write_all(fd, line, (size_t)n);
        close(fd);
    }
    if (!prev.prepared)
        persistent_log("warning", "previous-boot",
                       "ended uncleanly (panic, reset, or power loss)");
}

static void
service_error(service_t *s, const char *detail)
{
    if (s) {
        snprintf(s->last_error, sizeof(s->last_error), "%s", detail ? detail : "failed");
        s_status_dirty = 1;
    }
    char line[256];
    int n = snprintf(line, sizeof(line), "%s: %s\n",
                     s && s->name[0] ? s->name : "service",
                     detail ? detail : "failed");
    if (n <= 0) return;
    if (n >= (int)sizeof(line)) n = (int)sizeof(line) - 1;
    /* ponytail: bound a pathological fork/respawn failure storm; add a real
     * log queue only if dropping beyond 128 errors per boot becomes useful. */
    if (s_error_count < VIGIL_ERROR_MAX) {
        int fd = open(VIGIL_ERROR_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            write_all(fd, line, (size_t)n);
            close(fd);
        }
        persistent_log("error", s && s->name[0] ? s->name : "service", detail);
        s_error_count++;
    } else if (s_error_count == VIGIL_ERROR_MAX) {
        persistent_log("error", "vigil", "error limit reached; later errors are console-only");
        s_error_count++;
    }
    write_all(2, "[VIGIL-ERROR] ", 14);
    write_all(2, line, (size_t)n);
}

static int
parse_policy(service_t *s, char *pol)
{
    s->max_restarts = 5;
    char *line = strtok(pol, "\r\n");
    if (!line || !strcmp(line, "respawn")) s->policy = POLICY_RESPAWN;
    else if (!strcmp(line, "oneshot")) s->policy = POLICY_ONESHOT;
    else if (!strcmp(line, "console") && !strcmp(s->run_cmd, "/bin/login"))
        s->policy = POLICY_CONSOLE;
    else if (!strcmp(line, "greeter") && !strcmp(s->run_cmd, "/bin/bastion"))
        s->policy = POLICY_GREETER;
    else return -1;
    /* A missing or legacy policy must not silently select ordinary fork
     * for either of the two supervised login programs. */
    if ((!strcmp(s->run_cmd, "/bin/login") && s->policy != POLICY_CONSOLE) ||
        (!strcmp(s->run_cmd, "/bin/bastion") && s->policy != POLICY_GREETER)) return -1;

    line = strtok(NULL, "\r\n");
    if (!line) return 0;
    const char key[] = "max_restarts=";
    if (strncmp(line, key, sizeof(key)-1)) return -1;
    const char *value = line + sizeof(key)-1;
    if (*value < '0' || *value > '9') return -1;
    errno = 0;
    char *end;
    long limit = strtol(value, &end, 10);
    if (errno || *end || limit > INT_MAX || strtok(NULL, "\r\n")) return -1;
    s->max_restarts = (int)limit;
    return 0;
}

static void
load_service(const char *name)
{
    if (s_nsvc >= VIGIL_MAX_SERVICES) {
        vigil_log(name);   /* don't drop a service silently */
        return;
    }
    service_t *s = &s_svcs[s_nsvc];
    memset(s, 0, sizeof(*s));
    /* Use memcpy after bounding to avoid -Wstringop-truncation on strncpy */
    size_t nlen = strlen(name);
    if (nlen >= sizeof(s->name)) nlen = sizeof(s->name) - 1;
    memcpy(s->name, name, nlen);
    s->name[nlen] = '\0';

    char path[320];

    snprintf(path, sizeof(path), "%s/%s/run", VIGIL_SERVICES_DIR, name);
    if (read_file(path, s->run_cmd, sizeof(s->run_cmd)) <= 0) return;

    char pol[128] = "respawn";
    snprintf(path, sizeof(path), "%s/%s/policy", VIGIL_SERVICES_DIR, name);
    int len = read_file(path, pol, sizeof(pol));
    if ((len < 0 && errno != ENOENT) || len == (int)sizeof(pol)-1 || parse_policy(s, pol)) {
        service_error(s, "invalid or unreadable policy");
        return;
    }

    /* Read optional boot mode filter */
    s->mode[0] = '\0';
    snprintf(path, sizeof(path), "%s/%s/mode", VIGIL_SERVICES_DIR, name);
    read_file(path, s->mode, sizeof(s->mode));

    /* Read optional cmdline-token gate.  The stress/diagnostic services used
     * to gate themselves (fork+exec+ELF-load, read /proc/cmdline, exit 0) —
     * eight wasted spawn cycles on every production boot.  With the token in
     * the service dir, vigil skips the spawn entirely unless the token is on
     * the kernel cmdline. */
    s->cmdline_tok[0] = '\0';
    snprintf(path, sizeof(path), "%s/%s/cmdline", VIGIL_SERVICES_DIR, name);
    read_file(path, s->cmdline_tok, sizeof(s->cmdline_tok));

    s->pid      = -1;
    s->session_fd = -1;
    s->restarts = 0;
    s->active   = 1;
    s_nsvc++;
    vigil_log(name);
}

/* A retry is a scheduled replacement, including after a failure before
 * fork. Session turnover also replaces the process but resets the budget. */
static void
schedule_restart(service_t *s, int turnover)
{
    if (!s->active || s_got_term) return;
    unsigned long now = prof_ms();
    if (turnover) {
        s->retries = 0;
        s->next_start = s->started + 1000; /* limit rapid clean turnover only */
    } else {
        /* A sustained daemon run starts a new failure streak. Time
         * alone must never turn a broken login into a good session. */
        if (s->policy == POLICY_RESPAWN && s->started && now >= s->started &&
            now - s->started >= STABLE_RUN_MS)
            s->retries = 0;
        if (s->retries >= s->max_restarts) {
            s->outcome = "Exhausted";
            s->active = 0;
            return;
        }
        unsigned long delay = 1000;
        for (int i = 0; i < s->retries && delay < MAX_BACKOFF_MS; i++) delay *= 2;
        s->next_start = now + delay;
        s->retries++;
    }
    if (s->restarts < INT_MAX) s->restarts++;
}

static void
launch_failed(service_t *s, const char *detail)
{
    service_error(s, detail);
    s->started = 0; /* no child: never credit time spent waiting to retry */
    schedule_restart(s, 0);
}

static void
start_service(service_t *s)
{
    if (!s->active || s->pid > 0 || s->scope || s_got_term) return;
    if (s->next_start) {
        unsigned long now = prof_ms();
        if (now < s->next_start) return;
    }
    /* Independent fork children have no capabilities until exec. Prepare quiet
     * output in the authorized parent; the child may only dup/close then exec.
     * Do not close stdout and hope a later open or libc stdio repair fills it.
     * Keep stderr, login and bastion interactive. No O_CLOEXEC here: open may
     * return fd 1 if stdout was absent, and dup2(1, 1) would not clear that flag. */
    int nullfd = -1;
    if (s_quiet &&
        strcmp(s->run_cmd, "/bin/login") != 0 &&
        strcmp(s->run_cmd, "/bin/bastion") != 0) {
        nullfd = open("/dev/null", O_WRONLY);
        if (nullfd < 0) {
            char detail[64];
            snprintf(detail, sizeof(detail), "open /dev/null failed (errno=%d)", errno);
            launch_failed(s, detail);
            return;
        }
    }

    /* The parent keeps a nonblocking, close-on-exec reader. The only
     * writer goes through login to this invocation's interactive shell. */
    int session[2] = {-1, -1};
    if (s->policy == POLICY_CONSOLE) {
        if (pipe(session) < 0 ||
            fcntl(session[0], F_SETFD, FD_CLOEXEC) < 0 ||
            fcntl(session[0], F_SETFL, O_NONBLOCK) < 0) {
            if (session[0] >= 0) close(session[0]);
            if (session[1] >= 0) close(session[1]);
            launch_failed(s, "could not prepare console notification");
            return;
        }
    }

    /* Single-threaded init. As with ordinary fork, the child only
     * rearranges descriptors, execs or exits. No post-fork registration
     * race and no scope ID in the child's arguments or environment. */
    int scoped = s->policy == POLICY_CONSOLE || s->policy == POLICY_GREETER;
    long result = scoped ? syscall(SYS_LOGIN_SCOPE, (long)SCOPE_FORK, 0UL, 0L) : fork();
    pid_t pid = result < 0 ? -1 : (pid_t)(unsigned int)result;
    if (pid == 0) {
        if (session[0] >= 0) {
            if (close(session[0]) < 0) _exit(127);
            if (session[1] != CONSOLE_SESSION_FD &&
                (dup2(session[1], CONSOLE_SESSION_FD) < 0 || close(session[1]) < 0))
                _exit(127);
        }
        if (nullfd >= 0) {
            if (dup2(nullfd, STDOUT_FILENO) < 0) _exit(127);
            if (nullfd != STDOUT_FILENO && close(nullfd) < 0) _exit(127);
        }

        /* Exec the binary directly when run_cmd is an absolute path — this
         * ensures exec_caps are applied to the target binary, not consumed
         * by a shell intermediary.  Shell commands (metacharacters, pipes)
         * still go through sh -c. */
        if (s->run_cmd[0] == '/') {
            char *arg = NULL;
            if (s->policy == POLICY_CONSOLE) arg = CONSOLE_SESSION_ARG;
            if (s->policy == POLICY_GREETER) arg = s->launched ? "--manual" : "--boot";
            char *argv[] = { s->run_cmd, arg, NULL };
            execv(s->run_cmd, argv);
        } else {
            char *argv[] = { "/bin/sh", "-c", s->run_cmd, NULL };
            execv("/bin/sh", argv);
        }
        _exit(127);
    }
    int fork_errno = errno;
    if (session[1] >= 0) close(session[1]);
    if (nullfd >= 0) close(nullfd);
    if (pid > 0) {
        if (scoped) s->scope = (unsigned long)result >> 32;
        s->session_fd = session[0];
        s->pid = pid;
        s->launched = 1;
        s->started = prof_ms();
        s->next_start = 0;
        s_status_dirty = 1;
    } else if (pid < 0) {
        if (session[0] >= 0) close(session[0]);
        char detail[64];
        snprintf(detail, sizeof(detail), "%sfork failed (errno=%d)",
                 scoped ? "login scope " : "", fork_errno);
        launch_failed(s, detail);
    }
}

/* readdir order reflects how the rootfs was assembled. On a desktop, give
 * the greeter the first chance to load before background daemons and the
 * clients that need its compositor. No sleep or readiness dependency: a
 * failed launch still goes through the same supervised retry path. */
static void
start_boot_services(void)
{
    service_t *greeter = NULL;
    for (int i = 0; i < s_nsvc; i++) {
        service_t *s = &s_svcs[i];
        if ((s->mode[0] && strcmp(s->mode, s_boot_mode)) ||
            (s->cmdline_tok[0] && !strstr(s_cmdline, s->cmdline_tok)))
            s->active = 0;
        if (!greeter && s->active && s->policy == POLICY_GREETER &&
            !strcmp(s_boot_mode, "graphical"))
            greeter = s;
    }

    if (greeter) {
        start_service(greeter);
        if (greeter->pid > 0)
            sched_yield();
    }
    for (int i = 0; i < s_nsvc; i++)
        if (&s_svcs[i] != greeter && s_svcs[i].active)
            start_service(&s_svcs[i]);
}

/* A ready notification is scoped by the pipe, never by PID reuse or by
 * elapsed time. Read it once, after waitpid; PID 1 must not block on EOF. */
static int
console_ready(service_t *s)
{
    if (s->policy != POLICY_CONSOLE || s->session_fd < 0) return 0;
    char byte;
    ssize_t n;
    do n = read(s->session_fd, &byte, 1); while (n < 0 && errno == EINTR);
    close(s->session_fd);
    s->session_fd = -1;
    return n == 1 && byte == CONSOLE_SESSION_READY;
}

/* Classify the service only after the root wait AND the last scope wait. */
static void
finish_service(service_t *s, int status)
{
    int ready = console_ready(s);
    int expected = s->expected_stop;
    int unresolved = s->scope_failed;
    s_status_dirty = 1;
    s->expected_stop = 0;
    s->scope_failed = 0;

    /* Shells can return the status of their last command. Bastion can
     * report a reviewed handoff instead of a clean direct wait. Neither
     * counts as turnover until the supervisor has verified zero members. */
    int turnover = !unresolved && WIFEXITED(status) &&
                   (ready || (s->policy == POLICY_GREETER &&
                     (WEXITSTATUS(status) == 0 || WEXITSTATUS(status) == GREETER_DRAIN)));
    int failed = !expected && !unresolved && !turnover &&
                 (s->policy == POLICY_CONSOLE || !WIFEXITED(status) || WEXITSTATUS(status) != 0);
    if (failed) {
        char detail[80];
        if (WIFSIGNALED(status))
            snprintf(detail, sizeof(detail), "terminated by signal %d", WTERMSIG(status));
        else if (s->policy == POLICY_CONSOLE)
            snprintf(detail, sizeof(detail), "console not established (status %d)", WEXITSTATUS(status));
        else
            snprintf(detail, sizeof(detail), "exited with status %d", WEXITSTATUS(status));
        service_error(s, detail);
    }
    if (!s->active || s_got_term) return;
    if (s->policy == POLICY_ONESHOT && !expected) {
        s->outcome = failed ? "Failed" : "Completed";
        s->active = 0;
        return;
    }
    if (!expected) schedule_restart(s, turnover);
}

static void
service_exited(service_t *s, int status)
{
    s_status_dirty = 1;
    s->pid = -1;
    if (!s->scope) {
        finish_service(s, status);
        return;
    }
    s->session_status = status;
}

/* Called after each waitpid pass, including for stopped services. Never
 * block the reaper or another login. Aegis counts zombies until ordinary
 * waitpid unlinks them. Errors and deadlines never discard a generation. */
static int
drain_session(service_t *s)
{
    if (!s->scope || (s->pid > 0 && !s->expected_stop)) return 0;
    unsigned long now = prof_ms();
    if (!s->draining_since) s->draining_since = now;
    unsigned long elapsed = now ? now - s->draining_since : SCOPE_LIMIT_MS;
    /* On manager loss let the compositor see EOF and release clients
     * first. Never use the delay itself as evidence of exit. */
    if (s->policy == POLICY_GREETER && elapsed < 250 &&
        (s->expected_stop || WIFSIGNALED(s->session_status))) return 1;

    long op = elapsed < SCOPE_KILL_MS && !s->scope_failed ? SCOPE_TERM : SCOPE_KILL;
    long remaining = syscall(SYS_LOGIN_SCOPE, op, s->scope);
    if (!remaining && s->pid <= 0) {
        dprintf(2, "[VIGIL] %s scope drained generation=%lu\n", s->name, s->scope);
        s->scope = s->draining_since = 0;
        finish_service(s, s->session_status);
        return 0;
    }
    if (!s->scope_failed && (remaining < 0 || elapsed >= SCOPE_LIMIT_MS)) {
        s->scope_failed = 1;
        service_error(s, remaining < 0 ? "login scope operation failed" :
                                        "login scope wait unresolved");
    }
    /* Slow down retries after the deadline. A manual restart cannot
     * bypass the gate either. */
    return !s->scope_failed;
}

/* Only ECHILD proves none remain. During shutdown, limit each batch so
 * continued adopted-child churn cannot starve the escalation clock. */
static int
reap_children(int shutdown)
{
    int remaining = VIGIL_MAX_SERVICES;
    while (!s_got_term || shutdown) {
        if (shutdown && !remaining--) return 0;
        int status, i;
        pid_t dead = waitpid(-1, &status, WNOHANG);
        if (dead <= 0) return dead < 0 && errno == ECHILD;
        for (i = 0; i < s_nsvc; i++) {
            service_t *s = &s_svcs[i];
            if (s->pid != dead) continue;
            if (shutdown)
                dprintf(2, "[POWER] reaped %s pid=%d status=%d\n", s->name, (int)dead, status);
            service_exited(s, status);
            break;
        }
#ifdef VIGIL_TRACE_UNMANAGED_WAITS
        /* The test knows the original parent; PID 1 doesn't. */
        if (i == s_nsvc) dprintf(2,"[WAIT-PROBE] reaped pid=%d\n",(int)dead);
#endif
    }
    return 0;
}

static void
stop_roots(int sig)
{
    for (int i = 0; i < s_nsvc; ++i) {
        service_t *s = &s_svcs[i];
        if (s->pid <= 0) continue;
        dprintf(2, "[POWER] %s %s pid=%d\n", sig == SIGTERM ? "TERM" : "KILL",
                s->name, (int)s->pid);
        if (kill(s->pid, sig) < 0 && errno != ESRCH)
            dprintf(2, "[POWER] signal failed pid=%d errno=%d\n", (int)s->pid, errno);
    }
}

/* One deadline for every service and every outstanding generation. A
 * root already collected by the main loop can still have adopted work. */
static int
shutdown_all(void)
{
    unsigned long start = prof_ms();
    int escalated = 0;
    for (int i = 0; i < s_nsvc; ++i) {
        service_t *s = &s_svcs[i];
        s->active = 0;
        if (s->pid > 0 || s->scope) {
            s->expected_stop = 1;
            s->outcome = "Stopped";
        }
    }
    stop_roots(SIGTERM);
    for (;;) {
        int empty = reap_children(1);
        for (int i = 0; i < s_nsvc; ++i) {
            service_t *s = &s_svcs[i];
            drain_session(s);
            if (s->pid > 0 || s->scope) empty = 0;
        }
        unsigned long now = prof_ms();
        if (!start || now < start || now - start >= SHUTDOWN_LIMIT_MS) {
            dprintf(2, "[POWER] unresolved children; power transition withheld\n");
            return -1;
        }
        if (empty) {
            dprintf(2, "[POWER] all children reaped\n");
            return 0;
        }
        if (!escalated && now - start >= SCOPE_KILL_MS) {
            stop_roots(SIGKILL);
            escalated = 1;
        }
        struct timespec delay = {0, 20000000};
        nanosleep(&delay, NULL);
    }
}

/* Aegis returns an error from sync on lost writes. libc sync() discards
 * that result. The power syscall includes another barrier and does not
 * return on success, so a return can never be a completion witness. */
static void
power_transition(int restart)
{
    for (int attempt = 1; attempt <= 2; ++attempt) {
        const char *stage = "sync";
        if (syscall(SYS_sync) == 0) {
            persistent_log("info", "vigil", "end=prepared");
            dprintf(2, "[POWER] synced; requesting %s attempt=%d\n",
                    restart ? "restart" : "shutdown", attempt);
            stage = "power";
            if (syscall(169, (long)restart) >= 0) errno = EIO;
        }
        int error = errno;
        persistent_log("error", "vigil", "end=failed");
        dprintf(2, "[POWER] %s failed errno=%d attempt=%d\n", stage, error, attempt);
        if (attempt == 1) {
            struct timespec delay = {1, 0};
            nanosleep(&delay, NULL);
        }
    }
    dprintf(2, "[POWER] power transition withheld after retry\n");
}

static void
scan_services(void)
{
    int fd = open(VIGIL_SERVICES_DIR, O_RDONLY);
    if (fd < 0) { vigil_log("cannot open " VIGIL_SERVICES_DIR); return; }

    char buf[4096];
    long n;
    while ((n = syscall(217, fd, buf, sizeof(buf))) > 0) {
        long pos = 0;
        while (pos < n) {
            struct linux_dirent64 *de = (struct linux_dirent64 *)(buf + pos);
            if (de->d_name[0] != '.' && de->d_type == 4)
                load_service(de->d_name);
            pos += de->d_reclen;
        }
    }
    close(fd);
}

static void
process_cmd(void)
{
    char cmd[192];
    if (read_file(VIGIL_CMD_PATH, cmd, sizeof(cmd)) <= 0) return;
    unlink(VIGIL_CMD_PATH);

    int i;
    if (strncmp(cmd, "status", 6) == 0) {
        char msg[160];
        for (i = 0; i < s_nsvc; i++) {
            int n = snprintf(msg, sizeof(msg), "vigil: service %s pid=%d restarts=%d\n",
                             s_svcs[i].name, (int)s_svcs[i].pid, s_svcs[i].restarts);
            if (n > 0 && (size_t)n < sizeof(msg)) write_all(1, msg, (size_t)n);
        }
        return;
    }
    char *sp = strchr(cmd, ' ');
    if (!sp) return;
    *sp = '\0';
    const char *svc_name = sp + 1;
    for (i = 0; i < s_nsvc; i++) {
        if (strcmp(s_svcs[i].name, svc_name) != 0) continue;
        if (strcmp(cmd, "stop") == 0 || strcmp(cmd, "restart") == 0) {
            s_status_dirty = 1;
            s_svcs[i].outcome = "Stopped";
            if (s_svcs[i].pid > 0) {
                s_svcs[i].expected_stop = 1;
                kill(s_svcs[i].pid, SIGTERM);
            }
            s_svcs[i].active = (strcmp(cmd, "restart") == 0) ? 1 : 0;
            if (s_svcs[i].active) {
                s_svcs[i].retries = 0;
                s_svcs[i].restarts = 0;
                s_svcs[i].next_start = 0;
            }
        } else if (strcmp(cmd, "start") == 0 && !s_svcs[i].active) {
            s_svcs[i].active = 1;
            s_svcs[i].retries = 0;
            s_svcs[i].restarts = 0;
            s_svcs[i].next_start = 0;
            s_status_dirty = 1;
        }
    }
}

/* Legacy installs may carry the live ISO's installer binaries. New factory
 * templates exclude them before installation. Live boots are marked
 * with aegis_live=1 on the kernel cmdline (gen-limine-conf.sh); when the
 * marker is absent we are on an installed disk, so drop the live-only state
 * on first boot. Subsequent boots find nothing to remove and skip.
 *
 * "Live-only state" is (1) the installer binaries and (2) any /etc/aegis/autologin
 * the live media shipped — an installed system MUST present the greeter, not
 * inherit the live ISO's passwordless auto-login. This runs only on the first
 * installed boot (gated by the installers-present check), so a user who later
 * opts into autologin via Settings → Users keeps it: we drop only what the live
 * media carried in, never a choice made on the running installed system. */
static void
remove_installers_if_installed(int is_live)
{
    static const char *paths[] = {
        "/apps/gui-installer/gui-installer",
        "/apps/gui-installer/app.ini",
        "/bin/installer",
        "/apps/gui-installer/icon.png",
        "/etc/aegis/caps.d/gui-installer",
        "/etc/aegis/caps.d/installer",
    };
    if (is_live) return;
    struct stat st;
    if (stat(paths[0], &st) != 0 && stat(paths[2], &st) != 0)
        return; /* already cleaned on an earlier boot */
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); i++)
        unlink(paths[i]);
    rmdir("/apps/gui-installer");  /* empty bundle dir → invisible to scans */
    /* Force the greeter on installed systems: strip any autologin the live
     * media carried. Re-enabled per-user via Settings → Users. */
    unlink("/etc/aegis/autologin");
    sync();
    vigil_log("installed system: installers + live autologin removed");
}

/* First-boot account setup (Raspberry Pi). The Pi image is flashed to disk with
 * no account, so on the first boot — before any login — run "Configure LoricaOS"
 * on the console so the owner sets their username + password. Shipped only in
 * the Pi image (/bin/configure is absent on x86), and it writes
 * /etc/aegis/configured, so this runs exactly once. The configurator holds the
 * kernel's first-boot exception (caps.d: firstboot AUTH INSTALL) to write the
 * account + the /etc/aegis tree; it forces the greeter and marks the system
 * configured itself. Called BEFORE the SIGCHLD reaper is installed so the
 * blocking wait here is unambiguous. */
static void
run_first_boot_setup(void)
{
    if (access("/etc/aegis/configured", F_OK) == 0) return;   /* already configured */

    if (access("/bin/configure", X_OK) != 0) {
        /* Not shipped on this image (x86 ships no /bin/configure; only the Pi
         * image does). Close the first-boot window anyway.
         *
         * The kernel's first-boot exception is armed by the ABSENCE of
         * /etc/aegis/configured (cap_policy_is_firstboot re-checks it on every
         * call). caps.d/configure ships on every image and grants
         * `firstboot AUTH INSTALL` — so returning here without writing the
         * marker left that grant permanently armed for the life of the system,
         * attached to a path nothing occupies. Anything that later came to
         * occupy /bin/configure would inherit AUTH + INSTALL + admin_session
         * with no credential. Writing the marker when there is nothing to
         * configure closes the window at the first boot, as intended.
         * (audit 2026-08-01, A9-H2.) */
        int fd = open("/etc/aegis/configured", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) { write_all(fd, "1\n", 2); close(fd); sync(); }
        return;
    }
    vigil_log("first boot: Configure LoricaOS");
    pid_t pid = fork();
    if (pid == 0) {
        char *argv[] = { (char *)"/bin/configure", NULL };
        execv(argv[0], argv);
        _exit(127);
    }
    if (pid > 0) { int st; waitpid(pid, &st, 0); }

    /* Remove the setup binary now that configure has exited (it must NOT delete
     * its own running executable — that deadlocks process teardown). Gate on the
     * configured marker so a failed/aborted run leaves configure in place to
     * retry. caps.d/configure is already gone (configure removed it), so even if
     * the binary lingered it would carry no first-boot authority. */
    if (access("/etc/aegis/configured", F_OK) == 0) {
        unlink("/bin/configure");
        sync();
    }
}

int
main(void)
{
    int is_live = 0;

    prof_mark("vigil-enter");   /* PID 1 reached user space */

    /* Set the OS hostname (the kernel default is the generic "aegis"). The OS
     * owns its own identity, so init sets it here — uname()/Settings/the shell
     * prompt all then report this. strlen, not a literal count: this call used
     * to pass 7 for "loricaos" and every prompt read "loricao". */
    static const char host[] = "lorica";
    int hostname_failed = sethostname(host, strlen(host)) < 0;

    /* Detect boot mode + quiet flag from kernel command line BEFORE any output */
    {
        char *cmdline = s_cmdline;
        read_file("/proc/cmdline", s_cmdline, sizeof(s_cmdline));
        if (strstr(cmdline, "boot=graphical"))
            memcpy(s_boot_mode, "graphical", 10);
        else if (strstr(cmdline, "boot=text"))
            memcpy(s_boot_mode, "text", 5);
        else if (access("/bin/bastion", X_OK) == 0)
            /* No explicit boot= on the cmdline: infer the mode from whether the
             * graphical stack is installed. The presence of the compositor's
             * display manager means "this is a desktop" — so a server that runs
             * `herald install desktop` (which lands /bin/bastion) comes up to the
             * greeter on its next boot with no bootloader edit, while a bare
             * server (no bastion) stays text. An explicit boot= above always
             * wins, so `boot=text` debug entries still force a text console. */
            memcpy(s_boot_mode, "graphical", 10);
        /* else keep default "text" */
        if (strstr(cmdline, "quiet"))
            s_quiet = 1;
        if (strstr(cmdline, "aegis_live"))
            is_live = 1;

        vigil_log("starting");
        if (hostname_failed) vigil_log("cannot set hostname");

        char msg[80] = "boot mode: ";
        size_t ml = strlen(msg);
        size_t bl = strlen(s_boot_mode);
        memcpy(msg + ml, s_boot_mode, bl);
        msg[ml + bl] = '\0';
        vigil_log(msg);
    }

    diagnostics_init();

    if (access("/etc/aegis/update/pending", F_OK) == 0 ||
        access("/etc/aegis/herald/transaction/state", F_OK) == 0) {
        static const char detail[] =
            "System update incomplete; run lorica-update to finish, or "
            "'herald recover rollback'";
        int fd = open(VIGIL_ERROR_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            write_all(fd, detail, sizeof(detail) - 1);
            write_all(fd, "\n", 1);
            close(fd);
        }
        persistent_log("error", "lorica-update", detail);
    }

    /* write PID file */
    {
        char pidbuf[32];
        int n = snprintf(pidbuf, sizeof(pidbuf), "%d\n", (int)getpid());
        int fd = open(VIGIL_PID_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) { write_all(fd, pidbuf, (size_t)n); close(fd); }
    }

    /* First boot on the Pi: set up the account before login (and before the
     * SIGCHLD reaper, so the blocking wait inside is clean). */
    run_first_boot_setup();

    signal(SIGUSR1, handle_usr1);
    struct sigaction power = { .sa_handler = handle_term };
    sigemptyset(&power.sa_mask);
    sigaddset(&power.sa_mask, SIGINT);
    sigaddset(&power.sa_mask, SIGTERM);
    if (sigaction(SIGTERM, &power, NULL) || sigaction(SIGINT, &power, NULL)) {
        dprintf(2, "[VIGIL-ERROR] cannot install power handlers\n");
        for (;;) sleep(60);
    }
    signal(SIGCHLD, handle_chld);

    remove_installers_if_installed(is_live);

    scan_services();

    /* Fallback: if no services were loaded (e.g. /etc/vigil/services doesn't
     * exist on this disk), register a built-in getty that runs login. */
    if (s_nsvc == 0) {
        vigil_log("no services, starting getty");
        service_t *s = &s_svcs[s_nsvc++];
        memset(s, 0, sizeof(*s));
        memcpy(s->name, "getty", 5);
        memcpy(s->run_cmd, "/bin/login", 10);
        s->policy       = POLICY_CONSOLE;
        s->session_fd   = -1;
        s->max_restarts = 5;
        s->pid          = -1;
        s->active       = 1;
    }

    start_boot_services();
    int i;
    publish_status();
    prof_mark("services-spawned");   /* all boot-mode services fork+exec'd */

    while (!s_got_term) {
        if (s_got_usr1) {
            s_got_usr1 = 0;
            process_cmd();
        }

        reap_children(0);
        if (s_got_term) break;

        int draining = 0;
        for (i = 0; i < s_nsvc; i++) {
            draining |= drain_session(&s_svcs[i]);
            if (s_svcs[i].active && s_svcs[i].pid <= 0)
                start_service(&s_svcs[i]);
        }
        publish_status();

        struct timespec ts = draining ? (struct timespec){ 0, 20000000 } :
                                        (struct timespec){ 1, 0 };
        nanosleep(&ts, NULL);
    }

    int restart = s_got_term == SIGINT;
    dprintf(2, "[POWER] begin %s\n", restart ? "restart" : "shutdown");
    if (shutdown_all() == 0) power_transition(restart);
    /* No automatic respawn or raw fallback after a failed barrier. */
    for (;;) sleep(60);
}
