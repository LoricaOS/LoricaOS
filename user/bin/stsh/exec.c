#include "stsh.h"

/* Leave any closed stdio slots untouched. Saved descriptors (including the
 * controlling terminal) must not survive exec inside a redirected function. */
int
sh_save_fd(int fd)
{
    return fcntl(fd, F_DUPFD_CLOEXEC, 3);
}

/* Take ownership of a newly opened file or pipe end. Redirect expansion can
 * exec a nested interpreter before the parent finishes preparing this job. */
static int
private_fd(int fd)
{
    if (fd < 0) return -1;
    int result = -1;
    if (fd <= 2) result = sh_save_fd(fd);
    else if (fcntl(fd, F_SETFD, FD_CLOEXEC) == 0) return fd;
    int error = errno;
    close(fd);
    errno = error;
    return result;
}

int
heredoc_stdin(const char *body)
{
    size_t len = strlen(body);
    /* Aegis pipes hold 4040 bytes. No capless fork-writer, tempfile, blocking
     * prefill, short-write acceptance, or silent truncation. */
    if (len > 4000) { errno = E2BIG; return -1; }
    int p[2];
    if (pipe(p) < 0) return -1;
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(p[1], body + done, len - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            int error = n == 0 ? EIO : errno;
            close(p[0]); close(p[1]); errno = error;
            return -1;
        }
        done += n;
    }
    close(p[1]);
    return private_fd(p[0]);
}

void
redir_close(int fds[3])
{
    for (int i = 0; i < 3; i++) {
        if (fds[i] >= 0) close(fds[i]);
        fds[i] = -1;
    }
}

/* Parent-only lexical evaluation. Each entry owns a snapshot of the effective
 * standard descriptor; `2>&1 >file` must differ from `>file 2>&1`. */
int
redir_prepare(const cmd_t *cmd, int fds[3], int input, int output)
{
    fds[0] = fds[1] = fds[2] = -1;
    if (input >= 0 && (fds[0] = sh_save_fd(input)) < 0) goto fail;
    if (output >= 0 && (fds[1] = sh_save_fd(output)) < 0) goto fail;
    for (int i = 0; i < cmd->nredirs; i++) {
        const redir_t *r = &cmd->redirs[i];
        char expanded[LINE_SIZE];
        const char *text=r->text;
        if (text && r->kind!=R_HERE) {
            if (run_expand_redirect(text,expanded,sizeof expanded)<0) goto fail;
            text=expanded;
        }
        int target = 1, fd = -1;
        switch (r->kind) {
        case R_IN: target = 0; fd = private_fd(open(text, O_RDONLY)); break;
        case R_HERE: target = 0; fd = heredoc_stdin(text); break;
        case R_OUT: case R_APPEND: case R_ERR:
            target = r->kind == R_ERR ? 2 : 1;
            fd = private_fd(open(text, O_WRONLY | O_CREAT |
                            (r->kind == R_APPEND ? O_APPEND : O_TRUNC), 0644));
            break;
        case R_ERR_OUT: case R_DUP: {
            char *end = NULL;
            long source = r->kind == R_ERR_OUT ? 1 : strtol(text, &end, 10);
            target = r->kind == R_ERR_OUT ? 2 : 1;
            /* Never let syntax discover private pipe/bootstrap descriptors. */
            if (source < 0 || source > 2 ||
                (r->kind == R_DUP && (!*text || *end))) {
                errno = EBADF;
                goto fail;
            }
            fd = sh_save_fd(fds[source] >= 0 ? fds[source] : (int)source);
            break;
        }
        }
        if (fd < 0) {
            dprintf(fds[2]>=0 ? fds[2] : STDERR_FILENO, "stsh: redirect %s: %s\n",
                    r->kind==R_HERE ? "heredoc" : text ? text : "2>&1", strerror(errno));
            goto cleanup;
        }
        if (fds[target] >= 0) close(fds[target]);
        fds[target] = fd;
    }
    return 0;
fail:
    dprintf(fds[2]>=0 ? fds[2] : STDERR_FILENO,
            "stsh: prepare descriptors: %s\n",strerror(errno));
cleanup:
    redir_close(fds);
    return -1;
}

int
redir_install(const int fds[3])
{
    for (int i = 0; i < 3; i++)
        if (fds[i] >= 0 && dup2(fds[i], i) < 0) return -1;
    return 0;
}

/* Child code cannot write diagnostics. Reserve 125 for pre-exec setup failure
 * and 127 for exec failure. A command returning either gets the same generic
 * parent diagnostic; do not claim these statuses uniquely identify exec. */
static int
child_status(int status, const char *name)
{
    int rc = WIFEXITED(status) ? WEXITSTATUS(status) :
             WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
    if (rc == 125 || rc == 127)
        fprintf(stderr, "stsh: %s: %s (status %d)\n", name,
                rc == 125 ? "child setup failed or command returned 125" :
                            "exec failed or command returned 127", rc);
    return rc;
}

int
sh_wait(pid_t pid, const char *name)
{
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        perror("stsh: waitpid"); return 1;
    }
    return child_status(status,name);
}

void
sh_reap_background(void)
{
    int status;
    for (;;) {
        pid_t pid=waitpid(-1,&status,WNOHANG);
        if (pid<0 && errno==EINTR) continue;
        if (pid<=0) break;
        child_status(status,"background job");
    }
}

static const char *
command_path(char **envp)
{
    for (int i = 0; envp && envp[i]; i++)
        if (!strncmp(envp[i], "PATH=", 5))
            return envp[i][5] ? envp[i] + 5 : STSH_DEFAULT_PATH;
    return STSH_DEFAULT_PATH;
}

/* Explicit paths stand alone. Otherwise skip empty PATH components (no
 * implicit cwd), then try the app bundle once. Never truncate a candidate. */
static const char *
next_candidate(const char *name, const char **path, char full[STSH_COMMAND_SIZE])
{
    if (!*path || !*name) return NULL;
    if (strchr(name, '/')) {
        *path = NULL;
        return name;
    }
    size_t n = strlen(name);
    while (**path) {
        const char *dir = *path;
        size_t len = strcspn(dir, ":");
        *path = dir + len;
        if (**path) (*path)++;
        if (!len || len + n + 2 > STSH_COMMAND_SIZE) continue;
        memcpy(full, dir, len);
        full[len] = '/';
        memcpy(full + len + 1, name, n + 1);
        return full;
    }
    *path = NULL;
    static const char apps[] = STSH_APPS "/";
    size_t prefix = sizeof(apps) - 1;
    if (prefix + 2 * n + 2 > STSH_COMMAND_SIZE) return NULL;
    memcpy(full, apps, prefix);
    memcpy(full + prefix, name, n);
    full[prefix + n] = '/';
    memcpy(full + prefix + n + 1, name, n + 1);
    return full;
}

const char *
sh_find_command(const char *name, char full[STSH_COMMAND_SIZE])
{
    const char *path = command_path(env_as_array()), *candidate;
    struct stat st;
    while ((candidate = next_candidate(name, &path, full)))
        if (access(candidate, X_OK) == 0 &&
            stat(candidate, &st) == 0 && S_ISREG(st.st_mode))
            return candidate;
    return NULL;
}

/* The old fork image cannot probe files. Try execve directly, including
 * later candidates when an earlier one exists but fails to load. */
void
sh_exec(char **argv, char **envp)
{
    char full[STSH_COMMAND_SIZE];
    const char *path = command_path(envp), *candidate;
    int error = ENOENT;
    while ((candidate = next_candidate(argv[0], &path, full))) {
        execve(candidate, argv, envp);
        if (error == ENOENT) error = errno;
    }
    errno = error;
}

static void
exec_cmd(cmd_t *cmd, char **envp)
{
    if (cmd->bootstrap) {
        char *av[]={STSH_PATH,"--state-v1",cmd->bootstrap,NULL};
        execve(STSH_PATH,av,envp);
        _exit(127);
    }
    if (!cmd->argv[0]) _exit(125);
    sh_exec(cmd->argv, envp);
    _exit(127);
}

static int
pipeline(cmd_t *cmds, int n, char **envp, int background)
{
    int pipes[MAX_PIPELINE - 1][2], np = 0, launched = 0;
    pid_t pids[MAX_PIPELINE];
    if (n < 1 || n > MAX_PIPELINE) return 1;
    for (; np < n - 1; np++) {
        int p[2];
        if (pipe(p) < 0) { perror("stsh: pipe"); goto fail; }
        pipes[np][0] = private_fd(p[0]);
        pipes[np][1] = private_fd(p[1]);
        if (pipes[np][0] < 0 || pipes[np][1] < 0) {
            if (pipes[np][0] >= 0) close(pipes[np][0]);
            if (pipes[np][1] >= 0) close(pipes[np][1]);
            perror("stsh: pipe descriptors"); goto fail;
        }
    }
    fflush(NULL);
    for (int i = 0; i < n; i++) {
        int fds[3];
        if (redir_prepare(&cmds[i], fds, i ? pipes[i-1][0] : -1,
                          i < n-1 ? pipes[i][1] : -1) < 0) goto fail;
        if (command_bootstrap(&cmds[i])<0) { redir_close(fds); goto fail; }
        pid_t pid = fork();
        if (pid == 0) {
            if (redir_install(fds) < 0) _exit(125);
            redir_close(fds);
            for (int j = 0; j < np; j++) {
                close(pipes[j][0]); close(pipes[j][1]);
            }
            /* Noninteractive fresh interpreters remain in their caller's job.
             * Every interactive pipeline stage belongs to one foreground group. */
            if (g_jobcontrol && setpgid(0, i ? pids[0] : 0) < 0) _exit(125);
            if (g_jobcontrol) {
                struct sigaction sa;
                memset(&sa,0,sizeof sa); sa.sa_handler=SIG_DFL;
                if (sigaction(SIGTTOU,&sa,NULL)<0) _exit(125);
            }
            if (g_tty_fd>=0) close(g_tty_fd);
            exec_cmd(&cmds[i], envp);
        }
        redir_close(fds);
        free(cmds[i].bootstrap); cmds[i].bootstrap=NULL;
        if (pid < 0) { perror("stsh: fork"); goto fail; }
        pids[launched++] = pid;
        if (g_jobcontrol && setpgid(pid, pids[0]) < 0 && errno != EACCES && errno != ESRCH) {
            perror("stsh: setpgid"); goto fail;
        }
    }
    for (int j = 0; j < np; j++) {
        close(pipes[j][0]); close(pipes[j][1]);
    }
    if (background) return 0;
    int tty = g_jobcontrol && g_tty_fd>=0;
    pid_t oldfg = tty ? tcgetpgrp(g_tty_fd) : -1;
    if (tty && tcsetpgrp(g_tty_fd, pids[0]) < 0)
        perror("stsh: foreground");
    int rc = 1;
    for (int i = 0; i < n; i++)
        rc = sh_wait(pids[i], cmds[i].argv[0] ? cmds[i].argv[0] : "pipeline");
    if (oldfg >= 0 && tcsetpgrp(g_tty_fd, oldfg) < 0)
        perror("stsh: restore foreground");
    return rc;
fail:
    for (int j = 0; j < np; j++) {
        close(pipes[j][0]); close(pipes[j][1]);
    }
    /* A half-built pipeline may still be reading the terminal or running
     * forever because its consumer was never started. Terminate before wait. */
    for (int j = 0; j < launched; j++)
        if (kill(pids[j], SIGKILL) < 0 && errno != ESRCH) perror("stsh: kill");
    for (int j = 0; j < launched; j++) sh_wait(pids[j], "aborted pipeline");
    return 1;
}

void
run_pipeline(cmd_t *cmds, int n, char **envp, int *last_exit)
{
    *last_exit = pipeline(cmds, n, envp, 0);
}

int
run_pipeline_bg(cmd_t *cmds, int n, char **envp)
{
    return pipeline(cmds, n, envp, 1);
}
