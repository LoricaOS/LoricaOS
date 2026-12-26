#define VIGIL_LOG_DIR  "logs"
#define VIGIL_STATUS VIGIL_LOG_DIR "/vigil.status"
#define VIGIL_ERROR_LOG VIGIL_LOG_DIR "/errors.log"
#define main vigil_program_main
#include "../user/bin/vigil/main.c"
#undef main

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

static void
cleanup(void)
{
    unlink(VIGIL_LOG);
    unlink(VIGIL_PREVIOUS_LOG);
    unlink(VIGIL_ERROR_LOG);
    unlink(VIGIL_STATUS);
    unlink(VIGIL_STATUS ".new");
    rmdir(VIGIL_LOG_DIR);
}

int
main(void)
{
    cleanup();
    diagnostics_init();

    service_t svc;
    memset(&svc, 0, sizeof(svc));
    memcpy(svc.name, "dock", 5);
    service_error(&svc, "exited with status 7");
    s_svcs[0] = svc;
    s_svcs[0].outcome = "Failed";
    strcpy(s_svcs[1].name, "not-this-boot");
    s_nsvc = 2;
    publish_status();
    if (!contains(VIGIL_STATUS, "dock\tFailed\t0\t0\texited with status 7\n") ||
        contains(VIGIL_STATUS, "not-this-boot") || s_status_dirty) return 1;
    s_svcs[0].pid = 23;
    s_svcs[0].active = 1;
    s_svcs[0].restarts = 1;
    s_status_dirty = 1;
    /* A failed publication must leave the previous complete snapshot
     * readable and the new state pending for the next supervisor pass. */
    if (mkdir(VIGIL_STATUS ".new", 0700)) return 1;
    publish_status();
    if (!s_status_dirty || !contains(VIGIL_STATUS, "dock\tFailed\t0\t0\t") ||
        rmdir(VIGIL_STATUS ".new")) return 1;
    publish_status();
    if (!contains(VIGIL_STATUS, "dock\tRunning\t23\t1\texited with status 7\n") ||
        contains(VIGIL_STATUS, "Failed")) return 1;

    /* A reaped login root does not imply a new attempt is eligible. Keep
     * the existing five fields; the generation is not a process ID. */
    service_t *session = &s_svcs[1];
    strcpy(session->name, "getty");
    session->active = 1;
    session->policy = POLICY_CONSOLE;
    session->scope = 321;
    service_exited(session, 0);
    publish_status();
    if (!contains(VIGIL_STATUS, "getty\tStopping\t0\t0\t-\n")) return 1;
    session->scope_failed = 1;
    s_status_dirty = 1;
    publish_status();
    if (!contains(VIGIL_STATUS, "getty\tFailed\t0\t0\t-\n")) return 1;
    persistent_log("info", "vigil", "end=clean");

    diagnostics_init();
    if (!contains(VIGIL_PREVIOUS_LOG, "dock: exited with status 7") ||
        !contains(VIGIL_PREVIOUS_LOG, "end=clean") ||
        !contains(VIGIL_ERROR_LOG, "recorded 1 error(s)"))
        return 1;

    /* The second boot has no clean-end marker: the third must report it. */
    diagnostics_init();
    if (!contains(VIGIL_ERROR_LOG, "ended uncleanly") ||
        !contains(VIGIL_LOG, "level=warning previous-boot"))
        return 1;

    cleanup();
    puts("vigil diagnostics: PASS");
    return 0;
}
