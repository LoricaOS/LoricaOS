#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <limits.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include "../../lib/aegis_power.h"
#include <signal.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <time.h>
#include <stdio.h>
#include "../../lib/boot_cmdline.h"
#include "../../lib/first_boot.h"
#include "../../lib/vigil_control.h"

/* Base skeleton + desktop overlay already total ~18 service dirs; 16 silently
 * dropped the overflow (readdir-last services never started). */
#define VIGIL_MAX_SERVICES  32
#ifndef VIGIL_SERVICES_DIR
#define VIGIL_SERVICES_DIR  "/etc/vigil/services"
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
#define VIGIL_STABLE_MS     60000UL
#define VIGIL_SHUTDOWN_MS   5000UL

typedef enum { POLICY_RESPAWN, POLICY_ONESHOT } policy_t;

typedef struct {
    char     name[VIGIL_SERVICE_NAME_SIZE];
    char     run_cmd[256];
    char     mode[16];         /* "graphical", "text", or "" (always) */
    char     cmdline_tok[48];  /* optional: start only if this token is on the
                                * kernel cmdline (test/diagnostic services) */
    policy_t policy;
    int      max_restarts;
    pid_t    pid;
    unsigned long stable_at_ms; /* zero when no runtime was measured */
    int      restarts;
    int      active;
    int      expected_stop;
} service_t;

static service_t s_svcs[VIGIL_MAX_SERVICES];
static int       s_nsvc = 0;
static volatile sig_atomic_t s_got_usr1;
static volatile sig_atomic_t s_got_term;
static const char *s_boot_mode = "text";
static char s_cmdline[BOOT_CMDLINE_SIZE];
static int  s_quiet = 0;             /* 1 = suppress startup messages */
static char s_boot_id[33];
static int  s_error_count = 0;

/* Zero is a valid boot timestamp. Keep clock failures distinct for timers. */
static unsigned long
monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return ULONG_MAX;
    return (unsigned long)ts.tv_sec * 1000UL + (unsigned long)(ts.tv_nsec / 1000000L);
}

/* Keep Vigil's timeline on the kernel's [BOOT] clock. */
static unsigned long
prof_ms(void)
{
    unsigned long ms = monotonic_ms();
    return ms == ULONG_MAX ? 0 : ms;
}

static void
write_all(int fd, const char *buf, size_t len)
{
    while (len > 0) {
        ssize_t n = write(fd, buf, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        buf += n;
        len -= (size_t)n;
    }
}

static void
vigil_log(const char *msg)
{
    if (s_quiet) return;
    char ts[40];
    snprintf(ts, sizeof(ts), "[%lu ms] vigil: ", prof_ms());
    write_all(1, ts, strlen(ts));
    write_all(1, msg, strlen(msg));
    write_all(1, "\n", 1);
}

/* prof_mark — a boot-profiling milestone that prints even under `quiet`, so a
 * production graphical boot can still be timed. Tagged [PROF] for grepping. */
static void
prof_mark(const char *phase)
{
    char b[96];
    snprintf(b, sizeof(b), "[PROF] %lu ms %s\n", prof_ms(), phase);
    write_all(1, b, strlen(b));
}

static void handle_usr1(int sig) { (void)sig; s_got_usr1 = 1; }
static void handle_term(int sig) { (void)sig; s_got_term = 1; }
/* SIGINT = clean REBOOT (ctrl-alt-del convention): same service teardown
 * and sync as poweroff, then sys_reboot(1) instead of S5. */
static volatile sig_atomic_t s_got_reboot;
static void handle_int(int sig)  { (void)sig; s_got_term = 1; s_got_reboot = 1; }
/* No-op SIGCHLD handler: its only job is to interrupt the supervisor's 1 s
 * nanosleep (EINTR) so a crashed service is reaped + respawned immediately
 * instead of up to a second late (SIG_DFL never interrupts the sleep). */
static void handle_chld(int sig) { (void)sig; }

/* Commands and service settings must fit in full. A prefix could be a
 * different executable, service name or boot token. Only ENOENT is optional. */
static int
read_setting(const char *path, char *buf, size_t size)
{
    buf[0] = '\0';
    int fd = open(path, O_RDONLY);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    size_t n = 0;
    while (n < size) {
        ssize_t got = read(fd, buf + n, size - n);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) { close(fd); return -1; }
        if (!got) break;
        n += (size_t)got;
    }
    close(fd);
    if (n == size || memchr(buf, '\0', n)) return -1;
    while (n && strchr(" \t\r\n", buf[n-1])) n--;
    buf[n] = '\0';
    return (int)n;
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
    if (fstat(fd, &st) == 0 && st.st_size + n <= VIGIL_LOG_MAX) {
        write_all(fd, line, (size_t)n);
        /* Commit the new boot's identity before services start. Otherwise
         * an early power loss can leave the old, clean log in its place. */
        if (st.st_size == 0 && fsync(fd) != 0)
            perror("vigil: sync boot log");
    }
    close(fd);
}

typedef struct {
    int exists;
    int clean;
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
        /* The installer copies the running live root, including its open
         * session. It is not a previous boot of the installed system. */
        const char *record = strstr(line, " level=");
        if (!record) continue;
        if (!strncmp(record, " level=info vigil: start live ", 30)) {
            p.exists = 0;
            break;
        }
        p.clean = !strcmp(record, " level=info vigil: end=clean\n");
        if (!strncmp(record, " level=error ", 13) || !strncmp(record, " level=panic ", 13))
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
    int kfd = open("/proc/dmesg", O_RDONLY);
    if (kfd < 0) return;
    ssize_t n = read(kfd, buf, sizeof(buf) - 1);
    close(kfd);
    if (n <= 0) return;
    buf[n] = '\0';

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
diagnostics_init(int is_live)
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
    snprintf(start, sizeof(start), "start %smode=%s", is_live ? "live " : "", s_boot_mode);
    persistent_log("info", "vigil", start);
    log_kernel_summary();

    previous_boot_t prev = read_previous_boot();
    if (!prev.exists || (prev.clean && prev.errors == 0)) return;

    char line[256];
    int n = 0;
    if (!prev.clean)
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
    if (!prev.clean)
        persistent_log("warning", "previous-boot",
                       "ended uncleanly (panic, reset, or power loss)");
}

static void
service_error(const service_t *s, const char *detail)
{
    char line[256];
    int n = snprintf(line, sizeof(line), "%s: %s\n",
                     s && s->name[0] ? s->name : "service",
                     detail ? detail : "failed");
    if (n <= 0) return;
    if (n >= (int)sizeof(line)) n = (int)sizeof(line) - 1;
    /* Bound log growth during repeated fork or respawn failures. */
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
parse_policy(service_t *s, const char *policy)
{
    s->max_restarts = 5;
    s->policy = POLICY_RESPAWN;
    if (!*policy) return 0;
    if (!strcmp(policy, "oneshot")) {
        s->policy = POLICY_ONESHOT;
        return 0;
    }
    static const char respawn[] = "respawn";
    static const char key[] = "max_restarts=";
    if (strncmp(policy, respawn, sizeof(respawn) - 1)) return -1;
    const char *p = policy + sizeof(respawn) - 1;
    if (!*p) return 0;
    size_t space = strspn(p, " \t\r\n");
    if (!space) return -1;
    p += space;
    if (strncmp(p, key, sizeof(key) - 1)) return -1;
    p += sizeof(key) - 1;
    if (*p < '0' || *p > '9') return -1;
    char *end;
    errno = 0;
    long limit = strtol(p, &end, 10);
    if (errno || *end || limit > INT_MAX) return -1;
    s->max_restarts = (int)limit;
    return 0;
}

static void
load_service(const struct dirent *de)
{
    const char *name = de->d_name;
    if (name[0] == '.' || (de->d_type != DT_DIR && de->d_type != DT_UNKNOWN)) return;
    if (!vigil_service_name_valid(name)) {
        service_error(NULL, "invalid service name");
        return;
    }
    char path[sizeof(VIGIL_SERVICES_DIR) + VIGIL_SERVICE_NAME_SIZE + sizeof("//cmdline")];
    if (de->d_type == DT_UNKNOWN) {
        struct stat st;
        snprintf(path, sizeof(path), "%s/%.*s", VIGIL_SERVICES_DIR, VIGIL_SERVICE_NAME_SIZE, name);
        if (lstat(path, &st) || !S_ISDIR(st.st_mode)) return;
    }
    if (s_nsvc >= VIGIL_MAX_SERVICES) {
        service_error(NULL, "too many services");
        return;
    }
    service_t *s = &s_svcs[s_nsvc];
    memset(s, 0, sizeof(*s));
    strcpy(s->name, name);

    snprintf(path, sizeof(path), "%s/%s/run", VIGIL_SERVICES_DIR, s->name);
    if (read_setting(path, s->run_cmd, sizeof(s->run_cmd)) <= 0) {
        service_error(s, "missing or invalid run command");
        return;
    }

    char pol[128];
    snprintf(path, sizeof(path), "%s/%s/policy", VIGIL_SERVICES_DIR, s->name);
    if (read_setting(path, pol, sizeof(pol)) < 0 || parse_policy(s, pol) < 0) {
        service_error(s, "invalid policy");
        return;
    }

    snprintf(path, sizeof(path), "%s/%s/mode", VIGIL_SERVICES_DIR, s->name);
    if (read_setting(path, s->mode, sizeof(s->mode)) < 0) {
        service_error(s, "invalid boot mode");
        return;
    }
    snprintf(path, sizeof(path), "%s/%s/cmdline", VIGIL_SERVICES_DIR, s->name);
    if (read_setting(path, s->cmdline_tok, sizeof(s->cmdline_tok)) < 0) {
        service_error(s, "invalid cmdline token");
        return;
    }

    s->pid      = -1;
    s->active   = 1;
    s_nsvc++;
    vigil_log(name);
}

static void
start_service(service_t *s)
{
    if (s->pid > 0) return;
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
            service_error(s, detail);
            return;
        }
    }

    pid_t pid = fork();
    if (pid == 0) {
        if (nullfd >= 0) {
            if (dup2(nullfd, STDOUT_FILENO) < 0) _exit(127);
            if (nullfd != STDOUT_FILENO && close(nullfd) < 0) _exit(127);
        }

        /* Exec the binary directly when run_cmd is an absolute path — this
         * ensures exec_caps are applied to the target binary, not consumed
         * by a shell intermediary.  Shell commands (metacharacters, pipes)
         * still go through sh -c. */
        if (s->run_cmd[0] == '/') {
            char *argv[] = { s->run_cmd, NULL };
            execv(s->run_cmd, argv);
        } else {
            char *argv[] = { "/bin/sh", "-c", s->run_cmd, NULL };
            execv("/bin/sh", argv);
        }
        _exit(127);
    }
    int fork_errno = errno;
    if (nullfd >= 0) close(nullfd);
    if (pid > 0) {
        s->pid = pid;
        unsigned long now = monotonic_ms();
        s->stable_at_ms = now <= ULONG_MAX - VIGIL_STABLE_MS ? now + VIGIL_STABLE_MS : 0;
    } else if (pid < 0) {
        char detail[64];
        snprintf(detail, sizeof(detail), "fork failed (errno=%d)", fork_errno);
        service_error(s, detail);
    }
}

static void
shutdown_all(void)
{
    int i;
    vigil_log("shutting down");
    for (i = 0; i < s_nsvc; i++)
        if (s_svcs[i].pid > 0) kill(s_svcs[i].pid, SIGTERM);

    unsigned long start = monotonic_ms();
    unsigned long waited = 0;
    while (waited < VIGIL_SHUTDOWN_MS) {
        int any = 0;
        for (i = 0; i < s_nsvc; i++)
            if (s_svcs[i].pid > 0) { any = 1; break; }
        if (!any) break;
        /* SIGCHLD can interrupt every sleep. Count elapsed time and cap the
         * last sleep at the deadline. Keep a bounded fallback without a clock. */
        unsigned long now = monotonic_ms();
        int timed = now != ULONG_MAX && now >= start;
        if (timed && now - start > waited) waited = now - start;
        if (waited >= VIGIL_SHUTDOWN_MS) break;
        unsigned long ms = VIGIL_SHUTDOWN_MS - waited;
        if (ms > 1000) ms = 1000;
        struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
        if (!nanosleep(&ts, NULL) || errno != EINTR || !timed) waited += ms;
        int status;
        pid_t p;
        while ((p = waitpid(-1, &status, WNOHANG)) > 0)
            for (i = 0; i < s_nsvc; i++)
                if (s_svcs[i].pid == p) s_svcs[i].pid = -1;
    }
    for (i = 0; i < s_nsvc; i++)
        if (s_svcs[i].pid > 0) kill(s_svcs[i].pid, SIGKILL);
}

static void
scan_services(void)
{
    DIR *dir = opendir(VIGIL_SERVICES_DIR);
    if (!dir) { service_error(NULL, "cannot open " VIGIL_SERVICES_DIR); return; }
    for (;;) {
        errno = 0;
        struct dirent *de = readdir(dir);
        if (!de) {
            if (errno == EINTR) continue;
            if (errno) service_error(NULL, "cannot read " VIGIL_SERVICES_DIR);
            break;
        }
        load_service(de);
    }
    closedir(dir);
}

static void
service_exited(service_t *s, int status)
{
    unsigned long stable_at = s->stable_at_ms;
    s->stable_at_ms = 0;
    s->pid = -1;
    if (s->expected_stop) {
        /* A requested restart leaves active set, even for a oneshot. It
         * doesn't consume an automatic restart or report SIGTERM as a crash. */
        s->expected_stop = 0;
        return;
    }
    /* Limit consecutive rapid respawns. A minute of stable runtime restores
     * the budget so ordinary logouts don't eventually disable the console. */
    if (s->policy == POLICY_RESPAWN && s->restarts && stable_at) {
        unsigned long now = monotonic_ms();
        if (now != ULONG_MAX && now >= stable_at) s->restarts = 0;
    }
    char detail[80];
    if (WIFSIGNALED(status)) {
        snprintf(detail, sizeof(detail), "terminated by signal %d", WTERMSIG(status));
        service_error(s, detail);
    } else if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
        snprintf(detail, sizeof(detail), "exited with status %d", WEXITSTATUS(status));
        service_error(s, detail);
    }
    if (!s->active) return;
    if (s->policy == POLICY_ONESHOT || s->restarts >= s->max_restarts)
        s->active = 0;
    else
        s->restarts++;
}

static void
publish_vigil_pid(void)
{
    /* Only advertise control once PID 1 can handle its signals. A failed
     * write or close must not leave a valid-looking partial marker. */
    const char tmp[] = VIGIL_PID_PATH ".tmp";
    if (getpid() != 1) {
        service_error(NULL, "cannot advertise Vigil outside PID 1");
        return;
    }
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd >= 0) {
        ssize_t n;
        do n = write(fd, "1\n", 2); while (n < 0 && errno == EINTR);
        if (!close(fd) && n == 2 && !rename(tmp, VIGIL_PID_PATH)) return;
        unlink(tmp);
    }
    service_error(NULL, "cannot publish " VIGIL_PID_PATH);
}

static void
process_cmd(void)
{
    char cmd[192];
    int n = read_setting(VIGIL_CMD_PATH, cmd, sizeof(cmd));
    /* Consume even malformed requests to release the single command slot.
     * If removal fails, don't execute a request that could be replayed. */
    if (unlink(VIGIL_CMD_PATH) != 0) {
        service_error(NULL, "cannot consume " VIGIL_CMD_PATH);
        return;
    }
    if (n <= 0) {
        service_error(NULL, "empty or unreadable control command");
        return;
    }

    int i;
    if (strcmp(cmd, "status") == 0) {
        char msg[160];
        for (i = 0; i < s_nsvc; i++) {
            snprintf(msg, sizeof(msg), "vigil: service %.*s pid=%d restarts=%d\n",
                     (int)sizeof(s_svcs[i].name), s_svcs[i].name,
                     (int)s_svcs[i].pid, s_svcs[i].restarts);
            write_all(1, msg, strlen(msg));
        }
        return;
    }
    char *sp = strchr(cmd, ' ');
    if (!sp || !vigil_service_name_valid(sp + 1)) {
        service_error(NULL, "invalid control command");
        return;
    }
    *sp = '\0';
    int stop = !strcmp(cmd, "stop");
    int restart = !strcmp(cmd, "restart");
    if (!stop && !restart && strcmp(cmd, "start")) {
        service_error(NULL, "unknown control command");
        return;
    }
    for (i = 0; i < s_nsvc; i++) {
        service_t *s = &s_svcs[i];
        if (strcmp(s->name, sp + 1)) continue;
        /* Starting an already active service leaves its restart count intact. */
        if (!stop && !restart && s->active) return;
        if ((stop || restart) && s->pid > 0 && !s->expected_stop) {
            if (kill(s->pid, SIGTERM) != 0) {
                service_error(s, "failed to signal service");
                return;
            }
            s->expected_stop = 1;
        }
        s->active = !stop;
        if (s->active) s->restarts = 0;
        return;
    }
    char detail[96];
    snprintf(detail, sizeof(detail), "unknown service: %.*s", VIGIL_SERVICE_NAME_SIZE, sp + 1);
    service_error(NULL, detail);
}

/* Only the installer has authority to remove live files. Refuse to start
 * services on a partial copy. Later autologin choices on a clean installation
 * are independent of this check. */
static const char *
check_installed_image(int is_live)
{
    if (is_live) return NULL;
    const char *paths[] = { "/bin/installer", "/apps/gui-installer/gui-installer" };
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        if (access(paths[i], F_OK) == 0)
            return "incomplete installation: live installer still present";
        if (errno != ENOENT) return "cannot check installed image";
    }
    return NULL;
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
static const char *
run_first_boot_setup(void)
{
    if (access(CONFIGURED_MARK, F_OK) == 0) return NULL;
    if (errno != ENOENT) return "cannot check " CONFIGURED_MARK;

    /* x86 images are marked at assembly time. A missing marker requires
     * real setup. PID 1 cannot create files under /etc/aegis. */
    if (access("/bin/configure", X_OK) != 0)
        return "setup required but /bin/configure is unavailable";
    vigil_log("first boot: Configure LoricaOS");
    pid_t pid = fork();
    if (pid == 0) {
        char *argv[] = { (char *)"/bin/configure", NULL };
        execv(argv[0], argv);
        _exit(127);
    }
    if (pid < 0) return "cannot start /bin/configure";
    int st;
    pid_t waited;
    do { waited = waitpid(pid, &st, 0); } while (waited < 0 && errno == EINTR);
    if (waited != pid) return "cannot wait for /bin/configure";
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) return "/bin/configure failed";
    if (access(CONFIGURED_MARK, F_OK) != 0) return "setup exited without " CONFIGURED_MARK;

    return NULL;
}

static void
read_boot_options(int *is_live)
{
    read_boot_cmdline(s_cmdline);
    /* Explicit modes win, graphical first if both are present. Without a
     * mode, a server upgraded to a desktop boots the newly installed greeter. */
    if (cmdline_has_token(s_cmdline, "boot=graphical"))
        s_boot_mode = "graphical";
    else if (cmdline_has_token(s_cmdline, "boot=text"))
        s_boot_mode = "text";
    else
        s_boot_mode = access("/bin/bastion", X_OK) == 0 ? "graphical" : "text";

    s_quiet = cmdline_has_token(s_cmdline, "quiet");
    *is_live = cmdline_has_token(s_cmdline, "aegis_live=1");
}

static int
service_matches_boot(const service_t *s)
{
    return (!s->mode[0] || !strcmp(s->mode, s_boot_mode)) &&
           (!s->cmdline_tok[0] || cmdline_has_token(s_cmdline, s->cmdline_tok));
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
    {
        static const char host[] = "lorica";
        if (sethostname(host, strlen(host)) != 0)
            vigil_log("failed to set hostname");
    }

    read_boot_options(&is_live);
    vigil_log("starting");
    char msg[80];
    snprintf(msg, sizeof(msg), "boot mode: %s", s_boot_mode);
    vigil_log(msg);

    diagnostics_init(is_live);

    if (remove_boot_file(VIGIL_PID_PATH) != 0)
        service_error(NULL, "cannot clear " VIGIL_PID_PATH);
    if (remove_boot_file(VIGIL_CMD_PATH) != 0)
        service_error(NULL, "cannot clear " VIGIL_CMD_PATH);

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

    /* First boot on the Pi: set up the account before login (and before the
     * SIGCHLD reaper, so the blocking wait inside is clean). */
    const char *error = check_installed_image(is_live);
    if (!error) error = run_first_boot_setup();
    if (error) {
        service_error(NULL, error);
        return 1;  /* Never start login with incomplete setup or live autologin. */
    }

    int notify_ready = signal(SIGUSR1, handle_usr1) != SIG_ERR;
    int shutdown_ready = signal(SIGTERM, handle_term) != SIG_ERR;
    int reboot_ready = signal(SIGINT, handle_int) != SIG_ERR;
    signal(SIGCHLD, handle_chld);
    if (notify_ready && shutdown_ready && reboot_ready)
        publish_vigil_pid();
    else
        service_error(NULL, "cannot install Vigil control signal handlers");

    scan_services();

    /* Fallback: if no services were loaded (e.g. /etc/vigil/services doesn't
     * exist on this disk), register a built-in getty that runs login. */
    if (s_nsvc == 0) {
        vigil_log("no services, starting getty");
        service_t *s = &s_svcs[s_nsvc++];
        memset(s, 0, sizeof(*s));
        memcpy(s->name, "getty", 5);
        memcpy(s->run_cmd, "/bin/login", 10);
        s->policy       = POLICY_RESPAWN;
        s->max_restarts = 5;
        s->pid          = -1;
        s->active       = 1;
    }

    int i;
    for (i = 0; i < s_nsvc; i++) {
        if (!service_matches_boot(&s_svcs[i])) {
            s_svcs[i].active = 0;
            continue;
        }
        start_service(&s_svcs[i]);
    }

    prof_mark("services-spawned");   /* all boot-mode services fork+exec'd */

    while (!s_got_term) {
        if (s_got_usr1) {
            s_got_usr1 = 0;
            process_cmd();
        }

        int status;
        pid_t dead;
        while ((dead = waitpid(-1, &status, WNOHANG)) > 0) {
            for (i = 0; i < s_nsvc; i++) {
                if (s_svcs[i].pid != dead) continue;
                service_exited(&s_svcs[i], status);
                break;
            }
        }

        /* Start each requested, respawning or previously failed service once
         * per pass, after reaping the previous instance. */
        for (i = 0; i < s_nsvc && !s_got_term; i++)
            if (s_svcs[i].active && s_svcs[i].pid <= 0)
                start_service(&s_svcs[i]);

        if (s_got_term || s_got_usr1) continue;
        struct timespec ts = { 1, 0 };
        nanosleep(&ts, NULL);
    }

    if (remove_boot_file(VIGIL_PID_PATH) != 0)
        service_error(NULL, "cannot remove " VIGIL_PID_PATH);
    shutdown_all();
    persistent_log("info", "vigil", "end=clean");
    sync();
    vigil_log(s_got_reboot ? "rebooting" : "powering off");
    if (aegis_power(s_got_reboot ? AEGIS_REBOOT : AEGIS_POWER_OFF) < 0)
        vigil_log("power control failed");
    for (;;) pause();
}
