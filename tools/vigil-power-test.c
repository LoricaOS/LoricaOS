/* Run the production PID 1 shutdown logic with no host process control,
 * no wall-clock waits and no real sync or power calls. */
#include <assert.h>
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static long fixture_call(long, ...);
static pid_t fixture_wait(pid_t, int *, int);
static int fixture_signal(pid_t, int);
static unsigned long now;
static int fixture_clock(clockid_t clock, struct timespec *ts)
{
    assert(clock == CLOCK_MONOTONIC);
    ts->tv_sec = now / 1000;
    ts->tv_nsec = (now % 1000) * 1000000;
    return 0;
}
static int fixture_sleep(const struct timespec *duration, struct timespec *rest)
{
    assert(!rest);
    now += duration->tv_sec * 1000 + duration->tv_nsec / 1000000;
    return 0;
}

#define VIGIL_LOG_DIR "."
#define VIGIL_ERROR_LOG "./errors"
#define VIGIL_STATUS "./status"
#define syscall fixture_call
#define waitpid fixture_wait
#define kill fixture_signal
#define clock_gettime fixture_clock
#define nanosleep fixture_sleep
#define main vigil_program_main
#include "../user/bin/vigil/main.c"
#undef main
#undef syscall
#undef waitpid
#undef kill
#undef clock_gettime
#undef nanosleep

static int term, escalated, fast, slow, helper, stuck, error, interrupted;
static int syncs, requests, sync_errors, power_errors, completions;
static jmp_buf transitioned;

static int fixture_signal(pid_t pid, int sig)
{
    assert(pid == 10 || pid == 11);
    if (sig == SIGTERM) {
        assert(now == 100 && !escalated);
        term++;
    } else {
        assert(sig == SIGKILL && pid == 11 && now == 100 + SCOPE_KILL_MS);
        escalated++;
    }
    return 0;
}

static pid_t fixture_wait(pid_t pid, int *status, int options)
{
    assert(pid == -1 && options == WNOHANG && term == 2);
    if (!interrupted++) { errno = EINTR; return -1; }
    if (!fast) { fast = 1; *status = SIGTERM; return 10; }
    if (stuck || !escalated) return 0;
    if (!slow) { slow = 1; *status = SIGKILL; return 11; }
    if (!helper) { helper = 1; *status = SIGKILL; return 12; }
    errno = ECHILD;
    return -1;
}

static long fixture_call(long number, ...)
{
    va_list args;
    va_start(args, number);
    if (number == SYS_LOGIN_SCOPE) {
        long op = va_arg(args, long);
        unsigned long scope = va_arg(args, unsigned long);
        va_end(args);
        assert(op == SCOPE_TERM || op == SCOPE_KILL);
        assert(scope == 41 || scope == 42);
        if (error) { errno = EIO; return -1; }
        if (scope == 41) return !fast;
        /* The second root was reaped before the request. Even ECHILD
         * is not a substitute for the outstanding generation's zero. */
        if (helper) assert(op == SCOPE_KILL);
        return !helper || now < 1500;
    }
    assert(fast && slow && helper && !s_svcs[2].scope);
    if (number == SYS_sync) {
        va_end(args);
        if (++syncs <= sync_errors) { errno = EIO; return -1; }
        return 0;
    }
    assert(number == 169 && va_arg(args, long) == (s_got_term == SIGINT));
    va_end(args);
    if (++requests <= power_errors) { errno = EIO; return -1; }
    ++completions;
    longjmp(transitioned, 1); /* Success does not return to userspace. */
}

static void setup(void)
{
    unlink(VIGIL_LOG);
    unlink(VIGIL_PREVIOUS_LOG);
    memset(s_svcs, 0, sizeof(s_svcs));
    s_nsvc = 3;
    s_svcs[0] = (service_t){.name="getty", .policy=POLICY_CONSOLE, .pid=10,
                             .scope=41, .session_fd=-1, .active=1};
    s_svcs[1] = (service_t){.name="daemon", .pid=11, .session_fd=-1, .active=1};
    s_svcs[2] = (service_t){.name="bastion", .policy=POLICY_GREETER, .pid=-1,
                             .scope=42, .session_fd=-1, .active=1};
    now = 100;
    term = escalated = fast = slow = helper = stuck = error = interrupted = 0;
    syncs = requests = sync_errors = power_errors = completions = s_got_term = 0;
}

static void check_transition(int sig, int bad_sync, int bad_power, int complete)
{
    setup();
    handle_term(sig);
    handle_term(sig == SIGINT ? SIGTERM : SIGINT);
    assert(s_got_term == sig);
    assert(shutdown_all() == 0 && now == 1500 && escalated == 1);
    for (int i = 0; i < s_nsvc; ++i) {
        service_t *s = &s_svcs[i];
        assert(!s->active && !s->scope && s->pid <= 0 && !s->restarts);
        start_service(s);
        assert(s->pid <= 0);
    }
    sync_errors = bad_sync;
    power_errors = bad_power;
    if (!setjmp(transitioned)) power_transition(sig == SIGINT);
    assert(completions == complete);
    assert(syncs == (bad_sync || bad_power ? 2 : 1) && requests == syncs - bad_sync);
    assert(rename(VIGIL_LOG, VIGIL_PREVIOUS_LOG) == 0);
    previous_boot_t prev = read_previous_boot();
    assert(prev.exists && prev.prepared == complete);
}

int main(void)
{
    for (int fail = 0; fail < 2; ++fail) {
        setup();
        handle_term(SIGTERM);
        stuck = !fail;
        error = fail;
        assert(shutdown_all() < 0 && now == 100 + SHUTDOWN_LIMIT_MS);
        assert(escalated == 1 && s_svcs[2].scope == 42 && !syncs && !requests);
    }
    check_transition(SIGTERM, 0, 0, 1);
    check_transition(SIGINT, 1, 0, 1);
    check_transition(SIGTERM, 0, 1, 1);
    check_transition(SIGINT, 2, 0, 0);
    check_transition(SIGTERM, 0, 2, 0);
    puts("vigil power: PASS (one deadline, adopted waits, failed barriers and one retry)");
}
