#define _GNU_SOURCE
#include "launch.h"
#include "../interactive.h"
#include <sys/syscall.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef LANTERN_BIN
#define LANTERN_BIN "/bin"
#endif
#ifndef LANTERN_PROC
#define LANTERN_PROC "/proc"
#endif
#define PROFILE_TEMPLATE LANTERN_RUNTIME "/lantern.XXXXXX"
static char profile_path[] = PROFILE_TEMPLATE;
static char owner_path[] = SLOT_PREFIX "XXXXXX";
static pid_t launcher;

/* Only async-signal-safe operations here. A populated profile may survive
 * termination, but it is private and never reused. */
static void interrupted(int sig)
{
    if (getpid() == launcher) {
        rmdir(profile_path);
        if (!unlink(owner_path)) rmdir(LOCK_PATH);
    }
    _exit(128 + sig);
}

static int reset_outputs(void)
{
    const char *paths[] = { FRAME_PATH, ERROR_PATH, CANCEL_PATH, READY_PATH };
    for (size_t i=0; i<sizeof(paths)/sizeof(paths[0]); i++) {
        if (unlink(paths[i]) && errno != ENOENT) {
            perror(paths[i]);
            return -1;
        }
    }
    return 0;
}

static int mark(const char *path)
{
    int fd = open(path, O_WRONLY|O_CREAT|O_EXCL, 0600);
    if (fd >= 0 && !close(fd)) return 0;
    perror(path);
    return -1;
}

/* Aegis ramfs exposes nested paths as flat entries in /tmp. Remove only
 * descendants of this run's freshly created profile, deepest first. */
static int remove_profile(const char *profile)
{
    const char *prefix = profile + sizeof(LANTERN_RUNTIME);
    while (rmdir(profile)) {
        if (errno != ENOTEMPTY) return -1;
        DIR *dir = opendir(LANTERN_RUNTIME);
        if (!dir) return -1;
        char child[512] = {0};
        size_t longest = 0;
        struct dirent *ent;
        while ((ent = readdir(dir))) {
            const char *name = ent->d_name;
            if (strncmp(name, prefix, strlen(prefix)) || name[strlen(prefix)] != '/' ||
                strstr(name, "/..") || strlen(name) <= longest) continue;
            int n = snprintf(child, sizeof(child), "%s/%s", LANTERN_RUNTIME, name);
            if (n<0 || n>=(int)sizeof(child)) {
                closedir(dir);
                errno = ENAMETOOLONG;
                return -1;
            }
            longest = strlen(name);
        }
        closedir(dir);
        if (!longest) { errno = ENOTEMPTY; return -1; }
        if (unlink(child) && rmdir(child)) return -1;
    }
    return 0;
}

static void fail_view(const char *message)
{
    fprintf(stderr, "[lantern] %s\n", message);
    if (publish_error(ERROR_PATH, message)) perror("lantern error output");
}

static void child_failure(const char *step)
{
    char msg[192];
    snprintf(msg, sizeof(msg), "%s (%s)", step, strerror(errno));
    fail_view(msg);
    _exit(127);
}

static void run_view(const char *url, const char *profile)
{
    const struct { const char *name, *value; } settings[] = {
        { "LD_LIBRARY_PATH", "/lib/lantern" },
        /* Route WebKit's bmalloc through glibc to avoid libpas crashes on Aegis. */
        { "Malloc", "1" },
        { "FONTCONFIG_PATH", "/lib/lantern/etc" },
        { "FONTCONFIG_FILE", "/lib/lantern/etc/fonts.conf" },
        { "GIO_MODULE_DIR", "/usr/lib/x86_64-linux-gnu/gio/modules" },
        { "GIO_USE_TLS", "gnutls" }, { "GIO_USE_NETWORK_MONITOR", "base" },
        { "GIO_USE_VFS", "local" }, { "GSETTINGS_BACKEND", "memory" },
        { "GIO_USE_PROXY_RESOLVER", "dummy" }, { "NO_AT_BRIDGE", "1" },
        { "EGL_PLATFORM", "surfaceless" }, { "LIBGL_ALWAYS_SOFTWARE", "1" },
        { "GALLIUM_DRIVER", "softpipe" },
        { "LC_ALL", "C.UTF-8" }, { "HOME", profile }, { "XDG_RUNTIME_DIR", profile },
        { "XDG_CONFIG_HOME", profile }, { "XDG_DATA_HOME", profile },
        { "XDG_CACHE_HOME", profile },
    };
    for (size_t i=0; i<sizeof(settings)/sizeof(settings[0]); i++) {
        if (setenv(settings[i].name, settings[i].value, 1))
            child_failure("Cannot set the renderer environment");
    }
    execl(LANTERN_BIN "/lantern-view", "lantern-view", url, "640", "400", (char *)NULL);
    child_failure("Cannot launch lantern-view");
}

static int report_view(int status)
{
    if (WIFEXITED(status) && !WEXITSTATUS(status)) {
        if (access(FRAME_PATH, F_OK) || mark(READY_PATH)) {
            fail_view("Renderer exited without a usable frame");
            return 1;
        }
        return 0;
    }
    if (access(ERROR_PATH, F_OK)) {
        char msg[96];
        if (WIFSIGNALED(status))
            snprintf(msg, sizeof(msg), "Renderer terminated by signal %d", WTERMSIG(status));
        else
            snprintf(msg, sizeof(msg), "Renderer exited with status %d", WEXITSTATUS(status));
        fail_view(msg);
    }
    return 1;
}

/* Only the two front ends inherit this channel. The network and content
 * helpers get their own WebKit IPC descriptors when GLib spawns them. */
static void select_endpoint(int fd, int other, int pixels)
{
    char channel[20], buffer[20];
    close(other);
    snprintf(channel, sizeof(channel), "%d", fd);
    snprintf(buffer, sizeof(buffer), "%d", pixels);
    if (setenv("LANTERN_CHANNEL", channel, 1) || setenv("LANTERN_PIXELS", buffer, 1))
        child_failure("Cannot pass the viewport");
}

static int new_viewport(void)
{
#ifdef SYS_memfd_create
    return (int)syscall(SYS_memfd_create, "lantern-viewport", 0);
#else
    errno = ENOSYS;
    return -1;
#endif
}

/* Reaping the view does not reap its helpers. They become children of
 * init and even a pending prewarm can still be starting. While we own
 * the single Lantern slot, check for orphaned WPE helpers before retry.
 * There is no need to signal or take control of any process. */
static int helpers_exiting(void)
{
    DIR *dir = opendir(LANTERN_PROC);
    if (!dir) return -1;
    int found = 0;
    struct dirent *ent;
    while ((ent = readdir(dir))) {
        const char *pid = ent->d_name;
        if (!*pid || pid[strspn(pid, "0123456789")]) continue;
        char path[sizeof(LANTERN_PROC) + 32];
        if (snprintf(path, sizeof path, LANTERN_PROC "/%s/status", pid) >= (int)sizeof path)
            continue;
        FILE *file = fopen(path, "r");
        if (!file) continue;
        char line[256], name[128] = "", state = 0;
        int parent = -1;
        while (fgets(line, sizeof line, file)) {
            if (sscanf(line, "Name: %127s", name) == 1) continue;
            if (sscanf(line, "State: %c", &state) == 1) continue;
            sscanf(line, "PPid: %d", &parent);
        }
        fclose(file);
        const char *base = strrchr(name, '/');
        base = base ? base + 1 : name;
        if ((parent == 1 || parent == -1) && state != 'Z' &&
            (!strcmp(base, "WPEWebProcess") || !strcmp(base, "WPENetworkProcess") ||
             !strcmp(base, "WPENetworkProce"))) {
            found = 1;
            break;
        }
    }
    closedir(dir);
    return found;
}

static int replace_profile(void)
{
    int busy = helpers_exiting();
    for (unsigned waits = 0; busy > 0 && waits < 100; ++waits) {
        usleep(100000);
        busy = helpers_exiting();
    }
    if (busy) fprintf(stderr, "[lantern] Could not confirm helper shutdown before relaunch\n");

    char fresh[] = PROFILE_TEMPLATE;
    if (!mkdtemp(fresh)) { perror("Lantern relaunch profile"); return -1; }
    if (remove_profile(profile_path)) perror("Lantern old profile cleanup");
    strcpy(profile_path, fresh);
    return 0;
}

/* The shell has a separate route to the launcher after a view dies.
 * A retry always gets a fresh viewport and pair of endpoints. */
static int supervise(const char *url, const char *profile, lantern_msg *retry)
{
    const char *mode = getenv("LANTERN_INTERACTIVE");
    if (mode && strcmp(mode, "1")) {
        fprintf(stderr, "Invalid Lantern mode\n");
        return 1;
    }
    int interactive = mode != NULL;
    int pair[2] = {-1, -1}, pixels = -1, control[2] = {-1, -1};
    if (interactive) {
        pixels = new_viewport();
        if (pixels < 0 || ftruncate(pixels, L_CAPACITY) ||
            socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) ||
            socketpair(AF_UNIX, SOCK_SEQPACKET, 0, control)) {
            if (pair[0] >= 0) { close(pair[0]); close(pair[1]); }
            perror("Lantern viewport");
            if (pixels >= 0) close(pixels);
            return 1;
        }
    }
    pid_t shell = fork();
    if (!shell) {
        if (interactive) {
            char fd[20];
            close(control[0]);
            snprintf(fd, sizeof fd, "%d", control[1]);
            if (setenv("LANTERN_SUPERVISOR", fd, 1) ||
                setenv("LANTERN_SLOT", owner_path, 1)) _exit(127);
            select_endpoint(pair[0], pair[1], pixels);
        }
        execl(LANTERN_BIN "/lantern-shell", "lantern-shell", url, (char *)NULL);
        perror("Cannot launch lantern-shell");
        _exit(127);
    }
    pid_t view = shell < 0 ? -1 : fork();
    if (!view) {
        if (interactive) {
            close(control[0]);
            close(control[1]);
            select_endpoint(pair[1], pair[0], pixels);
        }
        run_view(url, profile);
    }
    int saved = errno;
    if (interactive) {
        close(control[1]);
        close(pair[0]);
        close(pair[1]);
        close(pixels);
    }
    if (shell < 0) {
        if (interactive) close(control[0]);
        errno = saved;
        perror("Cannot start Lantern");
        return 1;
    }
    int failed = view < 0;
    if (failed) fail_view("Cannot start the renderer");
    int restart = 0;
    unsigned waits = 0;
    while (view > 0 || shell > 0) {
        int status;
        pid_t pid = waitpid(-1, &status, interactive && shell < 0 ? WNOHANG : 0);
        if (!pid) {
            if (++waits > 100) {
                fprintf(stderr, "[lantern] View still running after close. Cannot force exit.\n");
                failed = 1;
                break;
            }
            usleep(100000);
            continue;
        }
        if (pid < 0) {
            if (errno == EINTR) continue;
            perror("Lantern wait");
            return 1;
        }
        if (pid == shell) {
            shell = -1;
            if (interactive && WIFEXITED(status) && WEXITSTATUS(status) == L_RELAUNCH &&
                lantern_recv(control[0], retry) == 1 && retry->type == L_GO && retry->text[0])
                restart = 1;
            else if (!WIFEXITED(status) || WEXITSTATUS(status)) failed = 1;
            /* The snapshot viewer still uses its file cancellation path.
             * Interactive shutdown is bounded by the wait loop above. */
            if (!interactive && view > 0 && mark(CANCEL_PATH)) failed = 1;
        } else if (pid == view) {
            view = -1;
            if (interactive) {
                if (!WIFEXITED(status) || WEXITSTATUS(status)) failed = 1;
            } else if (report_view(status)) failed = 1;
        }
    }
    if (interactive) close(control[0]);
    return restart && view < 0 ? L_RELAUNCH : failed;
}

/* A fork-only child has no VFS write capability on Aegis. Reserve in
 * the launcher, with a per-run marker for the interactive shell's EOF
 * fallback. Never remove another launcher's reservation. */
static int reserve(void)
{
    if (mkdir(LOCK_PATH, 0700)) {
        perror("Cannot reserve Lantern slot " LOCK_PATH);
        return -1;
    }
    int fd = mkstemp(owner_path);
    if (fd < 0 || close(fd)) {
        perror("Cannot create Lantern slot marker");
        if (fd >= 0) unlink(owner_path);
        rmdir(LOCK_PATH);
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2 || !argv[1][0]) {
        fprintf(stderr, "Usage: lantern URL\n");
        return 2;
    }
    umask(077);
    if (setenv("LANTERN_LAUNCHED", "1", 1) || signal(SIGCHLD, SIG_DFL) == SIG_ERR) {
        perror("Lantern setup");
        return 1;
    }
    if (!mkdtemp(profile_path)) { perror("Lantern profile"); return 1; }
    if (reserve()) { rmdir(profile_path); return 1; }
    launcher = getpid();
    struct sigaction stop = { .sa_handler = interrupted };
    sigemptyset(&stop.sa_mask);
    int rc = 1;
    if (sigaction(SIGTERM, &stop, NULL) || sigaction(SIGINT, &stop, NULL) ||
        sigaction(SIGHUP, &stop, NULL)) {
        perror("Lantern signal setup");
    } else if (!reset_outputs()) {
        lantern_msg retry;
        char url[sizeof retry.text];
        const char *next = argv[1];
        while ((rc = supervise(next, profile_path, &retry)) == L_RELAUNCH) {
            if (replace_profile()) { rc = 1; break; }
            strcpy(url, retry.text);
            next = url;
            fprintf(stderr, "[lantern] Relaunching at %s\n", next);
        }
    }
    if (reset_outputs()) rc = 1;
    if (remove_profile(profile_path)) { perror("Lantern profile cleanup"); rc = 1; }
    if (unlink(owner_path) || rmdir(LOCK_PATH)) { perror("Lantern slot cleanup"); rc = 1; }
    return rc;
}
