/* Aegis-only guest test broker. The kernel enforces the mask on spawn and
 * as a ceiling across every fork/exec by Lantern and WebKit. Interactive
 * runs also allow NET_SOCKET for the policy-selected networking helper.
 * Only the serial console is copied into the new fd table. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/wait.h>
#ifdef LANTERN_ALLDAY
#include <time.h>
#endif
#include <unistd.h>

#ifdef NATIVE_LIVE
int fetch_live_site(void);
#endif

/* Aegis x86-64 ABI, kernel/cap/cap.h and sys_spawn. */
enum { SYS_AEGIS_SPAWN = 514, READ = 1, WRITE = 2, VFS_OPEN = 1,
       VFS_WRITE = 2, VFS_READ = 3, NET_SOCKET = 7, THREAD_CREATE = 9, IPC = 15 };
struct capability { uint32_t kind, rights; };
static const struct capability ceiling[64] = {
    {VFS_OPEN, READ}, {VFS_WRITE, WRITE}, {VFS_READ, READ},
    {THREAD_CREATE, READ}, {IPC, READ},
#ifdef LANTERN_BROWSER
    {NET_SOCKET, READ},
#endif
};

#ifdef LANTERN_SOAK
/* Only the broker samples system memory. No access to other tasks' /proc
 * entries is required. Sequence numbers let the host detect lost records. */
static void sample(const char *phase)
{
    static unsigned sequence;
    unsigned free_kib;
    FILE *file = fopen("/proc/meminfo", "r");
    if (!file || fscanf(file, "MemTotal: %*u kB MemFree: %u kB", &free_kib) != 1) {
        fprintf(stderr, "[LANTERN-QA] Missing MemFree\n");
        _exit(1);
    }
    fclose(file);
#ifdef LANTERN_ALLDAY
    /* Host input can take several seconds between serial reads. */
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) _exit(1);
    fprintf(stderr, "[guest-ms=%ld] [LANTERN-QA] sample %u %s %u KiB\n",
            now.tv_sec * 1000 + now.tv_nsec / 1000000, ++sequence, phase, free_kib);
#else
    fprintf(stderr, "[LANTERN-QA] sample %u %s %u KiB\n", ++sequence, phase, free_kib);
#endif
}
#endif

static int launch(void)
{
#ifdef NATIVE_LIVE
    if (fetch_live_site()) {
        perror("[LANTERN-QA] native fetch");
        return 1;
    }
#endif
#ifdef LANTERN_BROWSER
    char url[1024];
    FILE *start = fopen("/etc/lantern-url", "r");
    if (!start || fscanf(start, "%1023s", url) != 1) {
        fprintf(stderr, "[LANTERN-QA] Missing initial URL\n");
        return 1;
    }
    fclose(start);
    char *args[] = { "lantern", url, NULL };
#else
    char *args[] = { "lantern", "lantern://example.com/", NULL };
#endif
    /* This Debian build selects its portable GLib process launcher only
     * when Linux-specific namespace setup is off. Supply the setting only
     * inside the Aegis-masked disposable guest, never to an ordinary exec. */
    char *env[] = {
#ifdef LANTERN_BROWSER
        "LANTERN_INTERACTIVE=1",
#ifdef LANTERN_FAULT_TEST
        "LANTERN_FAULT_TEST=1",
#endif
        /* Attribute GIO connections to WebKit's helper in the serial log. */
        "G_MESSAGES_DEBUG=GLib-GIO",
#else
        "LANTERN_AEGIS_QA=1",
#ifndef NATIVE_LIVE
        "LANTERN_PINNED=1",
#endif
#endif
        "WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1",
        "JSC_useJIT=false",
        "JSC_numberOfGCMarkers=1",
        "WEBKIT_SKIA_CPU_PAINTING_THREADS=1",
        NULL
    };
    long pid = syscall(SYS_AEGIS_SPAWN, "/bin/lantern", args, env,
                       (long)STDERR_FILENO, ceiling);
    if (pid <= 0) {
        perror("[LANTERN-QA] confined spawn");
        return 1;
    }
    fprintf(stderr, "[LANTERN-QA] Aegis masked spawn pid=%ld (restricted)\n", pid);
    int status;
#ifdef LANTERN_SOAK
    for (;;) {
        pid_t done = waitpid((pid_t)pid, &status, WNOHANG);
        if (done > 0) break;
        if (done < 0 && errno != EINTR) return 1;
        sample("running");
        sleep(1);
    }
#else
    while (waitpid((pid_t)pid, &status, 0) < 0)
        if (errno != EINTR) return 1;
#endif
    if (!WIFEXITED(status) || WEXITSTATUS(status)) {
        fprintf(stderr, "[LANTERN-QA] Launcher failed (wait status %d)\n", status);
        return 1;
    }
    fprintf(stderr, "[LANTERN-QA] Launcher exited successfully\n");
    return 0;
}

int main(void)
{
#ifdef LANTERN_SOAK
#ifdef LANTERN_ALLDAY
    /* One continuous browser session. Leave the restored desktop alone
     * on subsequent boots of this disposable writable root. */
    FILE *first = fopen("/var/lantern-allday", "wx");
    if (!first) return errno == EEXIST ? 0 : 1;
    if (fclose(first)) return 1;
    int launches = 1;
#elif defined(LANTERN_FAULT_TEST)
    int launches = 10;
#else
    int launches = 2;
#endif
    sleep(3); /* Let the desktop and startup chime settle. */
    sample("baseline");
    for (int i = 0; i < launches; ++i) {
        if (launch()) return 1;
        /* Helpers can outlive the launcher. The host checks their exits
         * before accepting the settled sample or the next launch. */
        for (int j = 0; j < 12; ++j) {
            sleep(1);
            if (j == 11) {
                DIR *tmp = opendir("/tmp");
                if (!tmp) return 1;
                struct dirent *entry;
                while ((entry = readdir(tmp))) {
                    if (!strncmp(entry->d_name, "lantern.", 8)) {
                        fprintf(stderr, "[LANTERN-QA] Leftover %s\n", entry->d_name);
                        closedir(tmp);
                        return 1;
                    }
                }
                closedir(tmp);
            }
            sample(j == 11 ? "closed" : "closing");
        }
    }
    return 0;
#else
    return launch();
#endif
}
