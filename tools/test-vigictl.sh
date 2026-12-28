#!/bin/sh
# Never send real signals. The mock records what Vigil would receive.
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cat > "$tmp/kill.c" <<'C'
#include <stdio.h>
#include <signal.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/types.h>
#undef unlink
#include <unistd.h>
int test_unlink(const char *path)
{
    if (getenv("DENY_CLEANUP")) { errno = EPERM; return -1; }
    return unlink(path);
}
int test_kill(pid_t pid, int sig)
{
    if (getenv("DENY")) { errno = EPERM; return -1; }
    printf("%d %s\n", (int)pid, sig == SIGUSR1 ? "notify" :
           sig == SIGTERM ? "shutdown" : "unexpected");
    /* Vigil can consume the file immediately upon notification. */
    if (sig == SIGUSR1) {
        FILE *cmd = fopen(VIGIL_CMD_PATH, "r");
        if (!cmd) return -1;
        int c;
        while ((c = fgetc(cmd)) != EOF) putchar(c);
        fclose(cmd);
    }
    return 0;
}
C
${CC:-cc} -Wall -Wextra -Werror -O2 -Dkill=test_kill -Dunlink=test_unlink \
    -DVIGIL_CMD_PATH='"cmd"' -DVIGIL_PID_PATH='"pid"' \
    user/bin/vigictl/main.c "$tmp/kill.c" -o "$tmp/control"
cd "$tmp"
reject() {
    if "$@" >signal 2>err; then echo "unexpected success: $*" >&2; exit 1; fi
    test -s err && test ! -s signal || exit 1
}
notify() {
    ./control "$@" >signal 2>err
    printf '1 notify\n%s\n' "$*" | cmp - signal
    printf '%s\n' "$*" | cmp - cmd
    if [ "$1" = status ]; then
        grep -q 'status requested on the Vigil console' err
    else
        grep -q "$1 request sent" err
    fi
    rm cmd
}
reject ./control status
echo 1 >other
ln -s other pid
reject ./control status
rm pid
for pid in 10 1junk -1 0; do
    echo "$pid" >pid
    reject ./control shutdown
done
printf '1\n2\n' >pid
reject ./control status
echo 1 >pid
reject ./control status unexpected
reject ./control start
reject ./control start .hidden
reject ./control stop 'two
lines'
reject ./control start 'bad/name'
reject ./control restart "$(printf '%064d' 0)"
test ! -e cmd
notify start getty
notify stop getty
notify restart "$(printf '%063d' 0)"
notify status
printf 'stop getty\n' >cmd
reject ./control start getty
grep -q 'pending' err
printf 'stop getty\n' | cmp - cmd
./control shutdown >signal 2>err
printf '1 shutdown\n' | cmp - signal
printf 'stop getty\n' | cmp - cmd
rm cmd
reject env DENY=1 ./control status
test ! -e cmd
reject env DENY=1 DENY_CLEANUP=1 ./control status
grep -q 'cannot remove failed command' err
printf 'status\n' | cmp - cmd
rm cmd
mkdir cmd
reject ./control start getty
./control shutdown >signal 2>err
printf '1 shutdown\n' | cmp - signal
grep -q 'shutdown request sent' err
reject env DENY=1 ./control shutdown
echo "vigictl: PASS"
