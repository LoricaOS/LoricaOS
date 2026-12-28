#include "stsh.h"
#include <limits.h>
#include "../../lib/libinstall/admin_targets.h"

enum { CAP_DELEGATE = 13, CAP_QUERY = 14, CAP_READ = 1 };

static int s_has_delegate;

/* Indices follow the Aegis cap_slot_t ABI. */
static const char *const cap_names[] = {
    "NULL", "VFS_OPEN", "VFS_WRITE", "VFS_READ", "AUTH", "CAP_GRANT",
    "SETUID", "NET_SOCKET", "NET_ADMIN", "THREAD_CREATE", "PROC_READ",
    "DISK_ADMIN", "FB", [CAP_DELEGATE] = "CAP_DELEGATE", [CAP_QUERY] = "CAP_QUERY",
    "IPC", "POWER", "INSTALL", "NET_LISTEN", "ADMIN_AUTH", "MOUNT", "IPC_BIND",
    "AUDIO_CONTROL", "TIME", "VOLUME"
};
#define NUM_CAP_NAMES (sizeof cap_names / sizeof cap_names[0])
_Static_assert(NUM_CAP_NAMES <= CAP_TABLE_SIZE, "capability kinds must fit spawn mask");

static const char *
rights_str(unsigned int rights)
{
    static char buf[8];
    int i = 0;
    if (rights & 1) buf[i++] = 'r';
    if (rights & 2) buf[i++] = 'w';
    if (rights & 4) buf[i++] = 'x';
    if (i == 0) buf[i++] = '-';
    buf[i] = '\0';
    return buf;
}

static int
query_caps(long pid, cap_slot_t *slots)
{
    long n = syscall(SYS_CAP_QUERY, pid, (long)slots,
                     (long)(CAP_TABLE_SIZE * sizeof *slots));
    if (n > CAP_TABLE_SIZE) { errno = EOVERFLOW; return -1; }
    return (int)n;
}

static int
can_delegate(const cap_slot_t *slots, int count)
{
    for (int i = 0; i < count; i++)
        if (slots[i].kind == CAP_DELEGATE && (slots[i].rights & CAP_READ))
            return 1;
    return 0;
}

/* This cache controls only prompt/history. The kernel checks live authority
 * on each query and masked spawn. */
void
caps_init(void)
{
    cap_slot_t slots[CAP_TABLE_SIZE];
    int n = query_caps(0, slots);
    s_has_delegate = can_delegate(slots, n);
}

int
has_cap_delegate(void)
{
    return s_has_delegate;
}

int
caps_builtin(int argc, char **argv)
{
    long pid = 0;
    if (argc > 1) {
        char *end;
        pid = strtol(argv[1], &end, 10);
        if (argc != 2 || end == argv[1] || *end || pid < 0 || pid > INT_MAX) {
            fprintf(stderr, "usage: caps [pid]\n");
            return 1;
        }
    }
    cap_slot_t slots[CAP_TABLE_SIZE];
    int ret = query_caps(pid, slots);
    if (ret < 0) {
        if (errno == EPERM)
            fprintf(stderr, "caps: permission denied (CAP_QUERY not held)\n");
        else
            perror("caps");
        return 1;
    }

    int first = 1;
    for (int i = 0; i < ret; i++) {
        if (slots[i].kind == 0) continue;
        if (!first) printf(" ");
        first = 0;

        const char *name = (slots[i].kind < NUM_CAP_NAMES)
                           ? cap_names[slots[i].kind]
                           : "UNKNOWN";
        printf("%s(%s)", name, rights_str(slots[i].rights));
    }
    if (!first) printf("\n");
    return 0;
}

/*
 * sandbox_builtin — run a command with restricted capabilities.
 * Usage: sandbox -allow CAP1,CAP2 -- command args...
 * Requires CAP_DELEGATE.
 */
int
sandbox_builtin(int argc, char **argv, char **envp)
{
    if (argc < 5 || strcmp(argv[1], "-allow") || strcmp(argv[3], "--") || !*argv[4]) {
        fprintf(stderr, "usage: sandbox -allow CAP[,CAP,...] -- command [args...]\n");
        return 1;
    }

    cap_slot_t held[CAP_TABLE_SIZE];
    int n = query_caps(0, held);
    if (n < 0) { perror("sandbox: query capabilities"); return 1; }

    if (!can_delegate(held, n)) {
        fprintf(stderr, "sandbox: permission denied (CAP_DELEGATE not held)\n");
        return 1;
    }

    /* Spawn always copies the full mask. Request only rights from a single
     * live slot, never merge disjoint rights or assume every cap is rwx. */
    cap_slot_t mask[CAP_TABLE_SIZE] = {0};
    const char *name = argv[2];
    for (;;) {
        size_t len = strcspn(name, ",");
        unsigned kind;
        for (kind = 1; kind < NUM_CAP_NAMES; kind++)
            if (strlen(cap_names[kind]) == len && !memcmp(cap_names[kind], name, len))
                break;
        if (kind == NUM_CAP_NAMES || mask[kind].kind) {
            fprintf(stderr, "sandbox: invalid or duplicate capability '%.*s'\n", (int)len, name);
            return 1;
        }
        for (int i = 0; i < n; i++) {
            if (held[i].kind == kind && held[i].rights) {
                mask[kind] = held[i];
                break;
            }
        }
        if (!mask[kind].kind) {
            fprintf(stderr, "sandbox: %s not held\n", cap_names[kind]);
            return 1;
        }
        if (!name[len]) break;
        name += len + 1;
    }

    char path[256];
    int len = snprintf(path, sizeof path, "%s%s", argv[4][0] == '/' ? "" : "/bin/", argv[4]);
    if (len < 0 || len >= (int)sizeof path) {
        fprintf(stderr, "sandbox: command path too long\n");
        return 1;
    }
    long pid = syscall(SYS_SPAWN, (long)path, (long)&argv[4], (long)envp, -1L, (long)mask);
    if (pid < 0) { perror("sandbox: spawn"); return 1; }
    return sh_wait((pid_t)pid, argv[4]);
}

/*
 * grant_builtin — formerly granted a capability to a running process.
 * Runtime cap granting (sys_cap_grant, syscall 363) has been removed.
 * Capabilities are now granted by kernel policy at exec time.
 */
int
grant_builtin(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    dprintf(2, "grant: removed — caps are now granted by kernel policy at exec time\n");
    dprintf(2, "see /etc/aegis/caps.d/ for per-binary cap policies\n");
    return 1;
}

/* Command-scoped authentication. The shell never claims an inherited admin
 * session: login authenticates and authorizes its exact allowlisted target.
 * Neither this UX nor the fresh-interpreter state protocol carries authority. */

int
admin_builtin(int argc, char **argv)
{
    if (argc<2 || argc>MAX_ARGV-2) {
        fprintf(stderr,"usage: admin command [args...]\n"
                "Authenticates one allowlisted administrative tool; shell sessions and\n"
                "commands do not inherit administrative authority.\n");
        return 1;
    }
    char path[256];
    if (strchr(argv[1],'/')) {
        if (snprintf(path,sizeof path,"%s",argv[1])>=(int)sizeof path) return 1;
    } else if (!strcmp(argv[1],"gui-installer")) {
        if (snprintf(path,sizeof path,"%s",ADMIN_GUI_INSTALLER_TARGET)>=(int)sizeof path) return 1;
    } else {
        if (snprintf(path,sizeof path,"/bin/%s",argv[1])>=(int)sizeof path) return 1;
    }
    if (!admin_target_caps(path)) {
        fprintf(stderr,"admin: command is not an allowlisted administrative tool\n");
        return 1;
    }
    /* Never PATH-search authentication targets or manufacture ready markers.
     * login is the authoritative fixed-path allowlist and credential boundary. */
    cmd_t cmd={0};
    cmd.argv[cmd.argc++]="/bin/login";
    cmd.argv[cmd.argc++]="--admin-exec";
    cmd.argv[cmd.argc++]=path;
    cmd.argv[cmd.argc++]="--";
    for (int i=2;i<argc;i++) cmd.argv[cmd.argc++]=argv[i];
    int status;
    run_pipeline(&cmd,1,env_as_array(),&status);
    return status;
}

int
deadmin_builtin(void)
{
    if (syscall(SYS_ADMIN_SESSION, 0L)<0) {
        perror("deadmin: drop shell session");
        return 1;
    }
    /* Drop the Lumen red-toolbar tint (mirror of admin_builtin). */
    fputs("\033]777;admin;0\007", stdout);
    fflush(stdout);
    puts("shell admin session dropped; independently authorized commands are unchanged.");
    return 0;
}
