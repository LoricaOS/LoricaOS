#include "stsh.h"
#include <sys/ioctl.h>
#include "../../lib/console_session.h"

/* A graphical terminal passes an already-open O_NOCTTY slave to stsh.
 * Unlike login on the console, this new session has no controlling tty
 * yet. Claim only an unassigned tty, never a foreground group belonging
 * to another job. The kernel checks session leadership and ownership. */
static int
init_job_control(void)
{
    /* Aegis returns a fallback window size even for non-tty descriptors,
     * so musl's isatty (TIOCGWINSZ) alone isn't sufficient here. */
    struct termios attrs;
    if (tcgetattr(STDIN_FILENO, &attrs) < 0)
        return errno == ENOTTY ? 0 : -1;
    /* Some targets have an interactive console but no process-group
     * syscalls. Keep jobs in the inherited group only on those systems.
     * Never treat a permission or foreground error as lack of support. */
    if (getpgid(0) < 0) {
        if (errno != ENOSYS) return -1;
        fputs("stsh: process groups unavailable; no job control\n", stderr);
        return 0;
    }
    struct sigaction sa = { .sa_handler = SIG_IGN };
    sigemptyset(&sa.sa_mask);
    pid_t fg = tcgetpgrp(STDIN_FILENO);
    if (fg == 0 || (fg < 0 && errno == ENOTTY)) {
        /* The emulator may set its initial size as soon as we claim the
         * PTY. Older Aegis kernels treat an unhandled SIGWINCH as fatal. */
        if (sigaction(SIGWINCH, &sa, NULL) < 0) return -1;
        if (ioctl(STDIN_FILENO, TIOCSCTTY, 0) < 0) return -1;
        fg = tcgetpgrp(STDIN_FILENO);
        if (fg >= 0 && fg != getpgrp()) { errno = EPERM; return -1; }
    }
    if (fg < 0) return -1;
    if (fg == 0) { errno = ENOTTY; return -1; }

    /* Keep the controlling descriptor even during a temporary redirect.
     * The shell must be able to restore its group from the background. */
    g_tty_fd = sh_save_fd(STDIN_FILENO);
    if (g_tty_fd < 0) return -1;
    if (fcntl(g_tty_fd, F_SETFD, FD_CLOEXEC) < 0 ||
        sigaction(SIGTTOU, &sa, NULL) < 0)
        return -1;
    g_jobcontrol = 1;
    return 0;
}

static int pty_session;

/* Opt-in graphical PTY hint. Only the local directory is published, never
 * command text. Keep the escape outside the editable prompt's column count. */
static void report_directory(const char *cwd)
{
    const char *enabled = env_get("LORICA_OSC7");
    if (!pty_session || !enabled || strcmp(enabled,"1")) return;
    static const char hex[] = "0123456789ABCDEF";
    char seq[16 + 3*256] = "\033]7;file://";
    size_t n = strlen(seq);
    while (*cwd) {
        unsigned char c = *cwd++;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || strchr("/-._~",c)) seq[n++] = c;
        else {
            seq[n++] = '%';
            seq[n++] = hex[c>>4];
            seq[n++] = hex[c&15];
        }
    }
    seq[n++] = '\a';
    write(STDOUT_FILENO,seq,n);
}

/*
 * build_prompt — format "user@loricaos:path$ " or "user@loricaos:path# ".
 * Replaces HOME prefix with ~.
 */
static void
build_prompt(char *prompt, int len)
{
    const char *user = env_get("USER");
    if (!user) user = "aegis";

    char cwd[256];
    if (!getcwd(cwd, sizeof(cwd)))
        strncpy(cwd, "?", sizeof(cwd));
    else
        report_directory(cwd);

    /* Replace HOME prefix with ~ */
    const char *home = env_get("HOME");
    char display_path[256];
    size_t n = home ? strlen(home) : 0;
    while (n > 1 && home[n - 1] == '/') n--;
    if (n && !strncmp(cwd, home, n) && (!cwd[n] || cwd[n] == '/')) {
        snprintf(display_path, sizeof(display_path), "~%s", cwd + n);
    } else {
        strncpy(display_path, cwd, sizeof(display_path));
        display_path[sizeof(display_path) - 1] = '\0';
    }

    char suffix = has_cap_delegate() ? '#' : '$';
    snprintf(prompt, len, "%s@loricaos:%s%c ", user, display_path, suffix);
}

/* A graphical session shell has no authority to signal arbitrary jobs.
 * Report unfinished direct children to the PTY owner rather than hiding
 * adoption behind a normal shell exit. Do not change script/login status. */
int
sh_exit_status(int status)
{
    hist_save();
    /* The GUI owner wants completion, not the last command's status:
     * even an explicit exit 124 must not masquerade as a pending job. */
    if (pty_session) return sh_reap_background() ? 0 : 124;
    return status;
}

int
main(int argc, char **argv, char **envp)
{
    char line[LINE_SIZE];

    /* Initialize environment */
    env_init(envp);
    /* A launcher may have changed directory after building its environment. */
    char cwd[256];
    if (getcwd(cwd, sizeof(cwd)))
        env_set("PWD", cwd);

    /* Ensure PATH is set */
    if (!env_get("PATH"))
        env_set("PATH", "/bin");

    /* Cache capability presence */
    caps_init();

    /* State is untrusted data, not a grant. Only a freshly exec'd interpreter
     * enters this path; cap/admin caches above are initialized independently. */
    if (argc==3 && !strcmp(argv[1],"--state-v1"))
        return run_bootstrap(argv[2]);
    if (argc>=2 && !strncmp(argv[1],"--state",7)) {
        fprintf(stderr,"stsh: unsupported interpreter state invocation\n");
        return 2;
    }

    /* -c command mode: run the string. Per POSIX the first operand after the
     * command_string is $0, and the rest are $1.. */
    if (argc >= 3 && strcmp(argv[1], "-c") == 0) {
        const char *a0     = (argc >= 4) ? argv[3] : argv[0];
        char      **params = (argc >= 5) ? &argv[4] : NULL;
        int         nparam = (argc >= 5) ? argc - 4 : 0;
        run_set_params(a0, params, nparam);
        return run_line(argv[2]);
    }

    /* Script-file mode: `stsh FILE [args...]` — run the file as a shell script
     * (this is what makes stsh usable as /bin/sh for `#!` shebangs). */
    if (argc >= 2 && argv[1][0] != '-') {
        return run_script(argv[1], &argv[2], argc - 2);
    }

    if (init_job_control() < 0) {
        perror("stsh: controlling terminal");
        return 1;
    }
    pty_session = argc == 2 && !strcmp(argv[1],"--pty-session");
    /* Scripts and pipeline helpers don't edit the session's history. */
    hist_init(has_cap_delegate());

    /* Display /etc/motd if it exists (login shell banner) */
    {
        FILE *motd = fopen("/etc/motd", "r");
        if (motd) {
            char buf[256];
            while (fgets(buf, sizeof(buf), motd))
                fputs(buf, stdout);
            fclose(motd);
        }
    }

    /* Ignore SIGCHLD delivery (the kernel does NOT auto-reap on SIG_IGN —
     * Aegis zombifies until an explicit waitpid; run_list()'s per-statement
     * WNOHANG drain does the actual reaping). */
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = SIG_IGN;
        sigaction(SIGCHLD, &sa, NULL);
    }

    if (console_session_ready(argc, argv) < 0) return 1;

    /* Test-harness marker — emitted once when stsh is about to draw its
     * first prompt. Lets Rust integration tests anchor reliably without
     * scraping the prompt itself (which has no trailing newline). */
    dprintf(2, "[STSH] ready\n");

    /* REPL — accumulates multi-line compound commands (if/for/while/case, open
     * quotes, trailing backslash) until the input is syntactically complete. */
    static char acc[1 << 16];
    int acc_len = 0;
    for (;;) {
        char prompt[512];

        if (acc_len == 0)
            build_prompt(prompt, sizeof(prompt));
        else
            snprintf(prompt, sizeof(prompt), "> ");   /* continuation prompt */

        int rlen = editor_readline(prompt, line, sizeof(line));
        if (rlen == -2) { acc_len = 0; continue; } /* cancel the entire input */
        if (rlen < 0) break;                     /* EOF */
        if (rlen == 0 && acc_len == 0) continue; /* empty or Ctrl-C at top */

        /* append this line (+ newline) to the accumulator */
        int add = (int)strlen(line);
        if (acc_len + add + 2 < (int)sizeof(acc)) {
            memcpy(acc + acc_len, line, add); acc_len += add;
            acc[acc_len++] = '\n'; acc[acc_len] = '\0';
        } else {
            fputs("stsh: input too large\n", stderr);
            acc_len = 0;
            continue;
        }

        if (sh_incomplete(acc))
            continue;                            /* keep reading */

        if (acc[0] && acc_len > 1) {
            hist_add(acc);
            run_program(acc);
        }
        acc_len = 0; acc[0] = '\0';
    }

    return sh_exit_status(g_last_exit);
}
