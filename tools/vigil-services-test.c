/* Real directory discovery and control files in a private working directory.
 * Simulate signals and reaping without launching or signalling host processes. */
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int signal_failed, terms[2], reaped, escalated;
static unsigned long now_ms, shutdown_ms;
static int clock_failed, interruptions;
static int mock_clock_gettime(clockid_t id, struct timespec *ts)
{
    assert(id == CLOCK_MONOTONIC);
    if (clock_failed) { errno = EIO; return -1; }
    ts->tv_sec = now_ms / 1000;
    ts->tv_nsec = (long)(now_ms % 1000) * 1000000;
    return 0;
}

static int close_failed;
static int mock_close(int fd)
{
    int rc = close(fd);
    if (!close_failed) return rc;
    errno = EIO;
    return -1;
}

static int mock_kill(pid_t pid, int sig)
{
    if (sig == SIGTERM) {
        assert(pid == 42 || pid == 43);
        assert(!shutdown_ms || shutdown_ms == now_ms);
        terms[pid - 42]++;
        return signal_failed ? -1 : 0;
    }
    assert(sig == SIGKILL && pid == 43 && now_ms - shutdown_ms == 5000);
    escalated++;
    return 0;
}

static int mock_nanosleep(const struct timespec *ts, struct timespec *remaining)
{
    (void)remaining;
    unsigned long ms = ts->tv_sec * 1000UL + ts->tv_nsec / 1000000;
    assert(ms && ms <= 1000 && now_ms - shutdown_ms < 5000);
    if (interruptions) {
        assert(ms >= 100);
        now_ms += 100;
        interruptions--;
        errno = EINTR;
        return -1;
    }
    now_ms += ms;
    return 0;
}

static pid_t mock_waitpid(pid_t pid, int *status, int options)
{
    assert(pid == -1 && options == WNOHANG);
    if (reaped || !terms[0]) return 0;
    reaped = 1;
    *status = 0;
    return 42;
}

#define kill mock_kill
#define clock_gettime mock_clock_gettime
#define fork() 42
#define close mock_close
#define getpid() 1
#define nanosleep mock_nanosleep
#define waitpid mock_waitpid
#define VIGIL_SERVICES_DIR "services"
#define VIGIL_CMD_PATH "vigil.cmd"
#define VIGIL_PID_PATH "vigil.pid"
#define VIGIL_LOG_DIR "."
#define VIGIL_ERROR_LOG "errors.log"
#define main vigil_program_main
#include "../user/bin/vigil/main.c"
#undef main
#undef getpid
#undef close
#undef waitpid
#undef nanosleep
#undef kill
#undef fork
#undef clock_gettime

static void put(const char *path, const char *value)
{
    FILE *f = fopen(path, "w");
    assert(f && fputs(value, f) >= 0 && !fclose(f));
}

static void command(const char *cmd)
{
    put(VIGIL_CMD_PATH, cmd);
    process_cmd();
    assert(access(VIGIL_CMD_PATH, F_OK) < 0);
}

static void test_respawns(void)
{
    service_t svc = { .name = "getty", .run_cmd = "/bin/login",
                      .active = 1, .policy = POLICY_RESPAWN, .max_restarts = 1 };
    /* Start at boot time zero. A minute of uptime earns the next restart
     * even with no budget left. Exercise logouts beyond 32-bit milliseconds. */
    svc.restarts = 1;
    for (int i = 0; i < 100; i++) {
        start_service(&svc);
        assert(svc.pid == 42);
        now_ms += i ? 86400000UL : 60000UL;
        service_exited(&svc, 0);
        assert(svc.active && svc.restarts == 1);
    }
    start_service(&svc);
    now_ms += 59999;
    service_exited(&svc, 0);
    assert(!svc.active);

    /* A failed sample at either end, or an apparent backwards jump, must
     * not turn a rapid exit into a stable run. */
    for (int i = 0; i < 3; i++) {
        svc.active = 1;
        svc.restarts = 1;
        clock_failed = i == 0;
        start_service(&svc);
        clock_failed = i == 1;
        if (i == 2) now_ms--;
        service_exited(&svc, 0);
        clock_failed = 0;
        assert(!svc.active);
    }
    svc.active = 1;
    svc.max_restarts = svc.restarts = 0;
    start_service(&svc);
    now_ms += 60000;
    service_exited(&svc, 0);
    assert(!svc.active && !svc.restarts);
}

int main(void)
{
    s_quiet = 1;
    assert(!mkdir("services", 0700));
    assert(!mkdir("services/.hidden", 0700));
    put("services/.hidden/run", "/bin/hidden");
    put("services/README", "ignored");
    assert(!mkdir("services/getty", 0700));
    put("services/getty/run", "/bin/login\r\n");
    put("services/getty/mode", ""); /* arm64 server */
    put("services/getty/policy", "respawn\nmax_restarts=1\n");
    assert(!symlink("getty", "services/alias"));
    assert(!mkdir("services/probe", 0700));
    put("services/probe/run", "stsh /test.sh\n");
    put("services/probe/cmdline", "probe\n");
    put("services/probe/mode", "graphical\n");
    put("services/probe/policy", "oneshot\n");

    struct dirent unknown = { .d_type = DT_UNKNOWN, .d_name = "alias" };
    load_service(&unknown);
    assert(!s_nsvc);
    strcpy(unknown.d_name, "getty");
    load_service(&unknown);
    assert(s_nsvc == 1);
    s_nsvc = 0;
    scan_services();
    assert(s_nsvc == 2 && !s_error_count);
    int first_is_getty = !strcmp(s_svcs[0].name, "getty");
    service_t *getty = &s_svcs[first_is_getty ? 0 : 1];
    service_t *probe = &s_svcs[first_is_getty ? 1 : 0];
    assert(!strcmp(getty->run_cmd, "/bin/login") && getty->max_restarts == 1);
    assert(!strcmp(probe->run_cmd, "stsh /test.sh") && probe->policy == POLICY_ONESHOT);
    s_boot_mode = "graphical";
    assert(service_matches_boot(getty) && !service_matches_boot(probe));
    strcpy(s_cmdline, "probe");
    assert(service_matches_boot(probe));

    test_respawns();
    start_service(getty);
    service_exited(getty, 0);
    assert(getty->active && getty->restarts == 1);
    /* A redundant start must not erase the last automatic restart. */
    start_service(getty);
    command("start getty\n");
    assert(getty->pid == 42 && getty->active && getty->restarts == 1 && !terms[0]);
    service_exited(getty, 0);
    assert(!getty->active);
    command("restart getty\n");
    assert(getty->active && getty->restarts == 0);
    probe->pid = 42;
    command("restart probe\n");
    command("restart probe\n");
    assert(terms[0] == 1 && probe->expected_stop && probe->pid == 42);
    service_exited(probe, SIGTERM);
    assert(probe->active && !probe->restarts && !probe->expected_stop && !s_error_count);
    service_exited(probe, 0);
    assert(!probe->active);
    getty->pid = 42;
    signal_failed = 1;
    command("stop getty\n");
    assert(getty->active && !getty->expected_stop && s_error_count == 1);
    signal_failed = 0;
    command("stop getty\n");
    assert(terms[0] == 3 && !terms[1] && getty->expected_stop);
    service_exited(getty, SIGTERM);
    assert(!getty->active && s_error_count == 1);

    /* A truncated command would otherwise match "start getty". */
    char oversized[300];
    memset(oversized, ' ', sizeof(oversized));
    memcpy(oversized, "start getty", 11);
    strcpy(oversized + sizeof(oversized) - 2, "x");
    const char *bad[] = { oversized, "", "restart\n", "start getty\nstop probe\n",
                          "bogus getty\n", "start missing\n" };
    int expected_errors = s_error_count;
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        command(bad[i]);
        expected_errors++;
        assert(!getty->active && !probe->active && s_error_count == expected_errors);
    }
    FILE *errors = fopen(VIGIL_ERROR_LOG, "r");
    char log[1024];
    assert(errors);
    log[fread(log, 1, sizeof(log) - 1, errors)] = '\0';
    assert(!fclose(errors) && strstr(log, "unknown service: missing\n"));

    /* A failed command removal must be visible and leave services alone. */
    assert(!mkdir(VIGIL_CMD_PATH, 0700));
    process_cmd();
    expected_errors++;
    assert(!getty->active && !probe->active && s_error_count == expected_errors);
    assert(!rmdir(VIGIL_CMD_PATH));
    command("status\n");
    assert(s_error_count == expected_errors);

    /* Only the child still running after the grace period gets SIGKILL. */
    command("start getty\n");
    command("start probe\n");
    assert(getty->active && probe->active);
    for (int i = 0; i < 2; i++) {
        terms[0] = terms[1] = reaped = escalated = 0;
        getty->pid = 42;
        probe->pid = 43;
        shutdown_ms = now_ms;
        clock_failed = i;
        /* SIGCHLD interrupts five sleeps at 100 ms. Without a clock, fall
         * back to five complete one-second sleeps. */
        interruptions = clock_failed ? 0 : 5;
        shutdown_all();
        assert(terms[0] == 1 && terms[1] == 1 && reaped && getty->pid == -1);
        assert(escalated == 1);
    }
    clock_failed = 0;

    /* An invalid gate must never load an ungated service. */
    memset(oversized, 'x', sizeof(oversized) - 1);
    oversized[sizeof(oversized) - 1] = '\0';
    put("services/probe/cmdline", oversized);
    put("services/getty/run", oversized);
    s_nsvc = 0;
    scan_services();
    expected_errors += 2;
    assert(!s_nsvc && s_error_count == expected_errors);
    service_t svc;
    assert(!parse_policy(&svc, "") && svc.max_restarts == 5);
    assert(!parse_policy(&svc, "respawn max_restarts=0") && !svc.max_restarts);
    assert(parse_policy(&svc, "oneshotx") < 0);
    assert(parse_policy(&svc, "respawn max_restarts=1x") < 0);
    assert(parse_policy(&svc, "respawn max_restarts=-1") < 0);
    assert(parse_policy(&svc, "respawn max_restarts=999999999999999999999") < 0);

    close_failed = 1;
    publish_vigil_pid();
    assert(s_error_count == expected_errors + 1 && access(VIGIL_PID_PATH, F_OK) < 0);
    assert(access(VIGIL_PID_PATH ".tmp", F_OK) < 0);
    close_failed = 0;
    publish_vigil_pid();
    FILE *pid = fopen(VIGIL_PID_PATH, "r");
    assert(pid && getc(pid) == '1' && getc(pid) == '\n' && getc(pid) == EOF);
    assert(!fclose(pid) && access(VIGIL_PID_PATH ".tmp", F_OK) < 0);
    puts("vigil services: PASS");
    return 0;
}
