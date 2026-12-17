#ifndef STSH_H
#define STSH_H

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <termios.h>
#include <dirent.h>
#include <sys/stat.h>
#include <errno.h>

/* ── Constants ── */

#define MAX_PIPELINE    8     /* max pipeline stages */
#define MAX_ARGV        64    /* max args per command */
#define LINE_SIZE       4096  /* input line buffer (configure scripts are wide) */
#define ENV_MAX         64    /* max environment variables */
#define HIST_SIZE       64    /* history ring buffer entries */
#define CAP_TABLE_SIZE  16    /* max capability slots to query */
#define MAX_TOKENS      256   /* max lexer tokens per line */
#define LEX_ARENA       8192  /* expanded-word scratch arena per line */
#define MAX_PARAMS      64    /* positional parameters $1..$n */
#define STSH_STATE_MAX  65536 /* encoded argv bootstrap, including terminating NUL */
#ifndef STSH_PATH
#define STSH_PATH "/bin/stsh"
#endif

/* ── Syscall numbers ── */

#define SYS_CAP_QUERY   362
#define SYS_SPAWN       514

/* ── Types ── */

typedef struct {
    unsigned int kind;
    unsigned int rights;
} cap_slot_t;

typedef enum { R_IN, R_OUT, R_APPEND, R_ERR, R_ERR_OUT, R_DUP, R_HERE } redir_kind;
typedef struct {
    redir_kind kind;
    char *text;
} redir_t;
#define MAX_REDIR 32

typedef struct {
    char *argv[MAX_ARGV + 1]; /* NULL-terminated */
    int   argc;
    redir_t redirs[MAX_REDIR]; /* lexical order, including repeated redirects */
    int nredirs;
    char *bootstrap;          /* fresh interpreter payload, never authority */
    int external_only;        /* `command`: bypass functions during preparation */
} cmd_t;

/* ── lexer.c ── */

typedef enum {
    T_WORD, T_PIPE, T_AND, T_OR, T_SEMI, T_AMP,
    T_LT, T_GT, T_GTGT, T_DGT, T_DGTAMP, T_GTAMP, T_DLESS,
    T_LPAREN, T_RPAREN, T_NEWLINE, T_EOF
} toktype_t;

typedef struct {
    toktype_t type;
    char     *text;   /* WORD tokens: RAW (unexpanded, still-quoted) word text */
} tok_t;

/* Structural tokenizer: splits raw text into tokens WITHOUT expanding words
 * (expansion is deferred to execution time in run.c so loop bodies re-expand
 * each pass). Returns token count (T_EOF appended), -1 on error, or
 * LEX_NEEDS_BODY when a here-document still needs its delimiter. */
enum { LEX_NEEDS_BODY = -2 };
int tokenize(const char *text, tok_t *toks, int maxtoks, char *arena, int arenalen);

/* Run `cmd` and append its stdout (trailing newlines stripped) to a buffer —
 * the $(...) / backtick capture primitive. Defined in run.c. */
void sh_capture(const char *cmd, char *buf, int *used, int cap);

/* ── run.c ── */

extern int g_last_exit;
extern int g_jobcontrol;
extern int g_tty_fd;           /* private controlling descriptor, never exec'd */

void run_set_params(const char *arg0, char **params, int nparams);
int  run_program(const char *text);              /* lex+parse+exec a whole program */
int  run_line(const char *line);                 /* alias for run_program */
int  run_script(const char *path, char **argv_from, int argc_from);
int  sh_incomplete(const char *buf);             /* interactive: needs more input? */
int  run_bootstrap(const char *payload);
int  run_expand_redirect(const char *raw, char *out, int cap);
int  command_bootstrap(cmd_t *cmd);

/* ── env.c ── */

void        env_init(char **envp);
const char *env_get(const char *key);
void        env_set(const char *key, const char *value);
int         env_unset(const char *key);   /* remove a var entirely; 0=found, -1=absent */
void        env_print_all(void);
char      **env_as_array(void);
void        env_expand(const char *src, char *dst, int dstlen, int last_exit);

/* ── editor.c ── */

int editor_readline(const char *prompt, char *buf, int buflen);

/* ── history.c ── */

void        hist_init(int privileged);
void        hist_add(const char *line);
const char *hist_prev(void);
const char *hist_next(void);
void        hist_save(void);
void        hist_reset_cursor(void);

/* ── complete.c ── */

void complete(char *buf, int *pos, int *len, const char *prompt);

/* ── caps.c ── */

void caps_init(void);
int  has_cap_delegate(void);
int  caps_builtin(int argc, char **argv);
int  grant_builtin(int argc, char **argv);
int  sandbox_builtin(int argc, char **argv, char **envp);
int  admin_builtin(int argc, char **argv);
int  deadmin_builtin(void);

/* ── exec.c ── */

void run_pipeline(cmd_t *cmds, int n, char **envp, int *last_exit);
int  run_pipeline_bg(cmd_t *cmds, int n, char **envp);
int  redir_prepare(const cmd_t *cmd, int fds[3], int input, int output);
int  redir_install(const int fds[3]);
void redir_close(int fds[3]);
int  sh_save_fd(int fd);       /* duplicate into the private namespace (>2) */
int  sh_wait(pid_t pid, const char *name);
int  sh_reap_background(void); /* true only if no waitable children remain */
int  sh_exit_status(int status);

/* Parent-only bounded pipe preparation. Oversized bodies fail, never truncate. */
int  heredoc_stdin(const char *body);

#endif /* STSH_H */
