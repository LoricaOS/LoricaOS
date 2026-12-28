#include "stsh.h"

/* With no job control, Ctrl-C reaches the shell and the command together.
 * A caught disposition resets on exec so commands still receive SIGINT. */
static void
catch_interrupt(int sig)
{
    (void)sig;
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

    /* Replace HOME prefix with ~ */
    const char *home = env_get("HOME");
    char display_path[256];
    if (home && home[0] && strncmp(cwd, home, strlen(home)) == 0) {
        snprintf(display_path, sizeof(display_path), "~%s",
                 &cwd[strlen(home)]);
    } else {
        strncpy(display_path, cwd, sizeof(display_path));
        display_path[sizeof(display_path) - 1] = '\0';
    }

    char suffix = has_cap_delegate() ? '#' : '$';
    snprintf(prompt, len, "%s@loricaos:%s%c ", user, display_path, suffix);
}

int
main(int argc, char **argv, char **envp)
{
    char line[LINE_SIZE];

    /* Initialize environment */
    env_init(envp);

    /* Ensure PATH is set */
    if (!env_get("PATH") && env_set("PATH", STSH_DEFAULT_PATH) < 0)
        return 2;

    /* Cache capability presence */
    caps_init();

    /* Initialize history (privileged = no disk persist) */
    hist_init(has_cap_delegate());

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
    if (argc >= 2 && strcmp(argv[1], "-c") == 0) {
        if (argc < 3) {
            fprintf(stderr, "stsh: -c requires a command string\n");
            return 2;
        }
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

    g_jobcontrol=isatty(STDIN_FILENO);
    /* Some kernels expose a console but no process-group syscalls. Only
     * ENOSYS selects shared-group operation. Never ignore setpgid failures. */
    if (g_jobcontrol && getpgid(0)<0 && errno==ENOSYS) {
        g_jobcontrol=0;
        struct sigaction sa;
        memset(&sa,0,sizeof sa); sa.sa_handler=catch_interrupt;
        sa.sa_flags=SA_RESTART;
        if (sigaction(SIGINT,&sa,NULL)<0) { perror("stsh: SIGINT"); return 1; }
    }
    /* A shell restoring its own group is temporarily in the background.
     * Noninteractive/fresh interpreters never manipulate terminal ownership. */
    if (g_jobcontrol) {
        /* Keep job control descriptor-scoped even while a function/builtin
         * temporarily redirects stdin. Children close this private duplicate. */
        g_tty_fd=sh_save_fd(STDIN_FILENO);
        if (g_tty_fd<0) { perror("stsh: controlling descriptor"); return 1; }
        struct sigaction sa;
        memset(&sa,0,sizeof sa); sa.sa_handler=SIG_IGN;
        sigaction(SIGTTOU,&sa,NULL);
    }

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
        if (rlen < 0) break;                     /* EOF */
        if (rlen == 0 && acc_len == 0) continue; /* empty or Ctrl-C at top */

        /* append this line (+ newline) to the accumulator */
        int add = (int)strlen(line);
        if (acc_len + add + 2 < (int)sizeof(acc)) {
            memcpy(acc + acc_len, line, add); acc_len += add;
            acc[acc_len++] = '\n'; acc[acc_len] = '\0';
        }

        if (sh_incomplete(acc))
            continue;                            /* keep reading */

        if (acc[0] && acc_len > 1) {
            hist_add(acc);
            run_program(acc);
        }
        acc_len = 0; acc[0] = '\0';
    }

    hist_save();
    return g_last_exit;
}
