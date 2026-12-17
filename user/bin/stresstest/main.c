/* Graphical soak fixture. Run with tools/test-soak.py: the host observes
 * each painted application and asks it to close via the ordinary UI.
 * Fork-only children have no ambient capabilities. Exec each I/O role;
 * use the inherited memfd for progress, not stderr from a fork child. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SELF "/bin/stresstest"
#define NW 5
#define LOAD(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define STORE(p, x) __atomic_store_n((p), (x), __ATOMIC_RELEASE)

static const char *const names[NW] = {
    "app-churn", "memfd-fork", "fs-churn", "fork-storm", "pipe-churn"
};
struct progress {
    unsigned ready, completed, errors;
};
struct scoreboard {
    unsigned start, stop;
    struct progress workers[NW];
};
static struct scoreboard *scores;

static int64_t millis(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) _exit(125);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* A timeout is a failure, never permission to signal arbitrary processes.
 * The outer VM deadline also bounds a worker stuck inside a syscall. */
static int join(pid_t pid, int64_t until)
{
    if (pid < 0) return -1;
    do {
        int status;
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 0;
            dprintf(2, "[STRESS] FAIL pid=%d status=%d\n", pid, status);
            errno = ECHILD;
            return -1;
        }
        if (r < 0 && errno != EINTR) return -1;
        usleep(1000);
    } while (millis() < until);
    dprintf(2, "[STRESS] FAIL join timeout pid=%d\n", pid);
    errno = ETIMEDOUT;
    return -1;
}

static int app_cycle(unsigned iteration)
{
    static const char *const apps[] = {
        "/apps/calculator/calculator", "/apps/terminal/terminal",
        "/apps/editor/editor", "/apps/sysmon/sysmon"
    };
    const char *path = apps[iteration % (sizeof(apps) / sizeof(apps[0]))];
    pid_t pid = fork();
    if (!pid) {
        execl(path, path, (char *)NULL);
        _exit(127);
    }
    if (join(pid, millis() + 15000)) return -1;
    dprintf(2, "[STRESS] app reaped cycle=%u pid=%d\n", iteration + 1, pid);
    usleep(500000); /* let the compositor retire this client's surfaces */
    return 0;
}

static int memfd_cycle(unsigned iteration)
{
    int fd = memfd_create("stress", 0);
    if (fd < 0) return -1;
    size_t size = 65536;
    if (ftruncate(fd, size)) { close(fd); return -1; }
    volatile uint8_t *m = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return -1;
    int rc = 0;
    for (int i = 1; i <= 4; ++i) {
        uint8_t value = 1 + (iteration + i) % 255;
        m[4096*i] = 0;
        pid_t pid = fork();
        if (!pid) { m[4096*i] = value; _exit(0); }
        if (join(pid, millis() + 5000)) { rc = -1; break; }
        if (m[4096*i] != value) { errno = EIO; rc = -1; break; }
    }
    return munmap((void *)m, size) ? -1 : rc;
}

/* Reads and writes may stop at a page boundary. */
static int transfer(int fd, void *buffer, size_t length, int writing)
{
    char *p = buffer;
    while (length) {
        ssize_t n = writing ? write(fd, p, length) : read(fd, p, length);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { if (!n) errno = EIO; return -1; }
        p += n;
        length -= n;
    }
    return 0;
}

static int file_cycle(unsigned iteration)
{
    char path[64], expected[4096], actual[4096];
    snprintf(path, sizeof(path), "/tmp/stress.%d.%u", getpid(), iteration % 8);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return -1;
    int rc = -1;
    for (int block = 0; block < 16; ++block) {
        memset(expected, iteration + block, sizeof(expected));
        if (transfer(fd, expected, sizeof(expected), 1)) goto out;
    }
    if (close(fd)) { fd = -1; goto out; }
    fd = open(path, O_RDONLY);
    if (fd < 0) goto out;
    for (int block = 0; block < 16; ++block) {
        memset(expected, iteration + block, sizeof(expected));
        if (transfer(fd, actual, sizeof(actual), 0)) goto out;
        if (memcmp(expected, actual, sizeof(actual))) { errno = EIO; goto out; }
    }
    if (read(fd, actual, 1) != 0) { errno = EIO; goto out; }
    rc = 0;
out:
    if (fd >= 0 && close(fd)) rc = -1;
    if (unlink(path)) rc = -1;
    return rc;
}

static int fork_cycle(unsigned iteration)
{
    (void)iteration;
    pid_t pid = fork();
    if (!pid) _exit(0);
    return join(pid, millis() + 5000);
}

static int pipe_cycle(unsigned iteration)
{
    int request[2], reply[2];
    if (pipe(request)) return -1;
    if (pipe(reply)) { close(request[0]); close(request[1]); return -1; }
    uint8_t token = iteration, response = 0;
    pid_t pid = fork();
    if (!pid) {
        close(request[1]);
        close(reply[0]);
        if (dup2(request[0], 0) < 0 || dup2(reply[1], 1) < 0) _exit(126);
        close(request[0]);
        close(reply[1]);
        execl(SELF, SELF, "reply", (char *)NULL);
        _exit(127);
    }
    close(request[0]);
    close(reply[1]);
    int rc = pid < 0 ? -1 : transfer(request[1], &token, 1, 1);
    close(request[1]);
    /* A one-byte reply fits in an empty pipe. Reap before reading so a
     * failed or wedged helper cannot leave us waiting for a reply. */
    if (pid > 0 && join(pid, millis() + 5000)) rc = -1;
    if (!rc && transfer(reply[0], &response, 1, 0)) rc = -1;
    close(reply[0]);
    if (!rc && response != (uint8_t)(token ^ 0xa5)) { errno = EIO; rc = -1; }
    return rc;
}

static int map_scores(int fd)
{
    scores = mmap(NULL, sizeof(*scores), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    return scores == MAP_FAILED ? -1 : 0;
}

static int worker(int index, int fd)
{
    static int (*const cycle[NW])(unsigned) = {
        app_cycle, memfd_cycle, file_cycle, fork_cycle, pipe_cycle
    };
    if (index < 0 || index >= NW || map_scores(fd)) return 2;
    close(fd);
    /* Vigil services start in / without a desktop session environment. */
    if (index == 0 && (setenv("HOME", "/home/live", 1) || chdir("/home/live")))
        return 2;
    struct progress *p = &scores->workers[index];
    STORE(&p->ready, 1);
    int64_t until = millis() + 15000;
    while (!LOAD(&scores->start)) {
        if (LOAD(&scores->stop) || millis() >= until) return 2;
        usleep(10000);
    }
    unsigned count = 0;
    while (!LOAD(&scores->stop)) {
        if (cycle[index](count)) {
            int error = errno;
            STORE(&p->errors, 1);
            dprintf(2, "[STRESS] FAIL worker=%s completed=%u errno=%d\n",
                    names[index], count, error);
            return 1;
        }
        STORE(&p->completed, ++count);
    }
    return count ? 0 : 1;
}

static int wait_for_lumen(void)
{
    struct sockaddr_un addr = { .sun_family = AF_UNIX, .sun_path = "/run/lumen.sock" };
    int64_t until = millis() + 90000;
    do {
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd >= 0) {
            int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
            close(fd);
            if (!rc) return 0;
        }
        usleep(500000);
    } while (millis() < until);
    return -1;
}

static int heartbeat(int64_t seconds, unsigned previous[NW])
{
    /* Aegis serializes one console write, capped at 256 bytes and the
     * current page. Keep the newline in that write: dprintf("%s\n", ...)
     * can flush a long report before the newline, letting another app
     * append its diagnostic to the last counter. */
    _Alignas(256) char line[256];
    int n = snprintf(line, sizeof(line), "[STRESS] t=%llds alive", (long long)seconds);
    if (n < 0 || (size_t)n >= sizeof(line)) return -1;
    for (int i = 0; i < NW; ++i) {
        struct progress *p = &scores->workers[i];
        unsigned completed = LOAD(&p->completed), errors = LOAD(&p->errors);
        if (completed <= previous[i] || errors) {
            dprintf(2, "[STRESS] FAIL progress worker=%s completed=%u errors=%u\n",
                    names[i], completed, errors);
            return -1;
        }
        int len = snprintf(line+n, sizeof(line)-n, " %s=%u/%u", names[i], completed, errors);
        if (len < 0 || (size_t)len >= sizeof(line)-n) return -1;
        n += len;
        previous[i] = completed;
    }
    line[n++] = '\n';
    ssize_t written;
    do written = write(STDERR_FILENO, line, n); while (written < 0 && errno == EINTR);
    return written == n ? 0 : -1;
}

static int supervise(int duration)
{
    if (wait_for_lumen()) return 1;
    dprintf(2, "[STRESS] lumen UP after wait\n");
    int fd = memfd_create("soak-progress", 0);
    if (fd < 0 || ftruncate(fd, 4096) || map_scores(fd)) return 1;
    char descriptor[16];
    snprintf(descriptor, sizeof(descriptor), "%d", fd);
    pid_t children[NW] = {0};
    int failed = 0;
    for (int i = 0; i < NW; ++i) {
        children[i] = fork();
        if (!children[i]) {
            execl(SELF, SELF, "worker", names[i], descriptor, (char *)NULL);
            _exit(127);
        }
        if (children[i] < 0) {
            dprintf(2, "[STRESS] FAIL spawn worker=%s errno=%d\n", names[i], errno);
            failed = 1;
            break;
        }
    }
    close(fd);
    int64_t until = millis() + 10000;
    for (int i = 0; !failed && i < NW; ++i) {
        while (!LOAD(&scores->workers[i].ready) && millis() < until) usleep(10000);
        if (!LOAD(&scores->workers[i].ready)) {
            dprintf(2, "[STRESS] FAIL startup worker=%s\n", names[i]);
            failed = 1;
        }
    }
    unsigned previous[NW] = {0};
    if (!failed) {
        dprintf(2, "[STRESS] start: %ds, %d workers\n", duration, NW);
        STORE(&scores->start, 1);
    }
    int64_t start = millis();
    for (int tick = 10; !failed && tick <= duration; tick += 10) {
        while (millis() < start + tick * 1000LL) {
            for (int i = 0; i < NW; ++i)
                if (LOAD(&scores->workers[i].errors)) failed = 1;
            if (failed) break;
            usleep(50000);
        }
        if (!failed && heartbeat((millis() - start) / 1000, previous)) failed = 1;
    }
    STORE(&scores->stop, 1);
    until = millis() + 20000;
    for (int i = 0; i < NW; ++i) {
        if (children[i] <= 0) continue;
        int rc = join(children[i], until);
        struct progress *p = &scores->workers[i];
        unsigned completed = LOAD(&p->completed), errors = LOAD(&p->errors);
        if (rc || errors || !completed || completed < previous[i]) failed = 1;
        dprintf(2, "[STRESS] %s %s pid=%d completed=%u errors=%u\n",
                rc ? "FAIL" : "reaped", names[i], children[i], completed, errors);
    }
    if (!failed)
        dprintf(2, "[STRESS] DONE all-alive after %ds, 0 total worker errors\n", duration);
    return failed;
}

static int duration_seconds(int argc, char **argv)
{
    if (argc > 2) return -1;
    char line[256];
    const char *value;
    if (argc == 2) {
        value = argv[1];
    } else {
        FILE *f = fopen("/proc/cmdline", "r");
        if (!f) return -1;
        int ok = fgets(line, sizeof(line), f) != NULL && strlen(line) < sizeof(line)-1;
        fclose(f);
        if (!ok) return -1;
        value = NULL;
        for (char *token = strtok(line, " \t\r\n"); token; token = strtok(NULL, " \t\r\n")) {
            if (strncmp(token, "soak_seconds=", 13)) continue;
            if (value) return -1;
            value = token + 13;
        }
        if (!value) return 600; /* original control media */
    }
    if (!*value || *value == '0' || strlen(value) > 5 ||
        strspn(value, "0123456789") != strlen(value)) return -1;
    return atoi(value);
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    if (argc == 2 && !strcmp(argv[1], "reply")) {
        uint8_t token;
        if (transfer(0, &token, 1, 0)) return 1;
        token ^= 0xa5;
        return transfer(1, &token, 1, 1) != 0;
    }
    if (argc == 4 && !strcmp(argv[1], "worker")) {
        for (int i = 0; i < NW; ++i)
            if (!strcmp(names[i], argv[2])) return worker(i, atoi(argv[3]));
        return 2;
    }
    int duration = duration_seconds(argc, argv);
    if (duration < 10 || duration > 86400 || duration % 10) return 2;
    int failed = supervise(duration);
    if (failed) dprintf(2, "[STRESS] FAIL incomplete workload\n");
    return failed;
}
