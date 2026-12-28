#include <unistd.h>

static int flushed;
static int track_sync(int fd)
{
    if (fsync(fd)) return -1;
    flushed++;
    return 0;
}

#define fsync track_sync
#define VIGIL_LOG_DIR  "logs"
#define VIGIL_ERROR_LOG VIGIL_LOG_DIR "/errors.log"
#define main vigil_program_main
#include "../user/bin/vigil/main.c"
#undef main
#undef fsync

static int
contains(const char *path, const char *needle)
{
    char buf[VIGIL_LOG_MAX + 1];
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t n = fread(buf, 1, VIGIL_LOG_MAX, f);
    fclose(f);
    buf[n] = '\0';
    return strstr(buf, needle) != NULL;
}

int
main(void)
{
    /* A live installer copies its active log with the root filesystem.
     * The first boot of the installed disk must not report a crash. */
    diagnostics_init(1);
    persistent_log("error", "live", "installer-only message");
    flushed = 0;
    diagnostics_init(0);
    if (!flushed || !contains(VIGIL_LOG, "vigil: start mode=text") ||
        !contains(VIGIL_PREVIOUS_LOG, "vigil: start live mode=text") ||
        access(VIGIL_ERROR_LOG, F_OK) == 0 || errno != ENOENT)
        return 1;

    /* Pass a real wait status through the supervisor's exit handler. */
    service_t svc = { .name = "dock", .active = 1, .policy = POLICY_ONESHOT };
    svc.pid = fork();
    if (svc.pid == 0) _exit(7);
    int status;
    if (svc.pid < 0 || waitpid(svc.pid, &status, 0) != svc.pid) return 1;
    service_exited(&svc, status);
    if (svc.active || svc.pid != -1 ||
        !contains(VIGIL_ERROR_LOG, "dock: exited with status 7\n"))
        return 1;
    persistent_log("info", "vigil", "end=clean");

    diagnostics_init(0);
    if (!contains(VIGIL_PREVIOUS_LOG, "level=error dock: exited with status 7\n") ||
        !contains(VIGIL_PREVIOUS_LOG, "end=clean") ||
        contains(VIGIL_LOG, "dock:") || contains(VIGIL_ERROR_LOG, "dock:") ||
        !contains(VIGIL_ERROR_LOG, "recorded 1 error(s)"))
        return 1;

    /* A detail mentioning the marker is not an orderly shutdown. */
    persistent_log("warning", "kernel", "no end=clean marker");
    diagnostics_init(0);
    if (contains(VIGIL_ERROR_LOG, "recorded 1 error(s)") ||
        !contains(VIGIL_ERROR_LOG, "ended uncleanly") ||
        !contains(VIGIL_LOG, "level=warning previous-boot"))
        return 1;

    persistent_log("warning", "kernel", "message containing level=panic text");
    persistent_log("info", "vigil", "end=clean");
    diagnostics_init(0);
    if (access(VIGIL_ERROR_LOG, F_OK) == 0 || errno != ENOENT ||
        contains(VIGIL_LOG, "level=warning previous-boot"))
        return 1;

    puts("vigil diagnostics: PASS");
    return 0;
}
