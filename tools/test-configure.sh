#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -UNDEBUG -Wall -Wextra -Werror -O2 -I"$root/user/lib/libinstall" \
    "$root/tools/test-configure.c" -o "$tmp/test"
cd "$tmp"
mkdir caps.d
echo 'firstboot AUTH INSTALL' > caps.d/configure
echo alice > autologin
printf 'alice\npassword\npassword\n' > answers

reject() {
    if ./test "$@" <answers >out 2>err; then
        echo "unexpected success: $* ($FAULT)" >&2
        exit 1
    else
        test "$?" = 1
    fi
    test -s err
    if grep -q 'OK: Account' out; then exit 1; fi
}

# A failed setup must leave first-boot authority and the retry path intact.
export FAULT
for FAULT in check hash autologin account open write short fsync close rename; do
    reject
    test ! -e configured
    test ! -e configured.tmp
    test -s caps.d/configure
    case "$FAULT" in
        check|hash|autologin) test ! -e account && test -s autologin || exit 1 ;;
        account)
            test -e account
            test ! -e autologin
            grep -q 'may have been written' err
            ;;
        *) grep -q 'setup incomplete' err ;;
    esac
done

# A missing autologin file is fine. Once committed, never prompt again.
FAULT=
./test <answers >out
grep -q 'OK: Account' out
printf '1\n' | cmp - configured
test ! -e caps.d/configure
echo alice > autologin
./test </dev/null >out
grep -q 'already configured' out
test -s autologin

# A cleanup warning after publication does not reopen first boot.
mv configured caps.d/configure
FAULT=caps.d/configure ./test <answers >out 2>err
test ! -e autologin
grep -q warning err
printf '1\n' | cmp - configured

test "$(./test hostname)" = lorica
./test hostname lorica
./test hostname "$(printf '%064d' 0)" >out
test ! -s out
reject hostname "$(printf '%065d' 0)"
reject hostname extra args
for FAULT in denied noop uname unterminated; do
    reject hostname requested
done
FAULT=uname reject hostname
if FAULT= ./test hostname >&- 2>err; then exit 1; fi
test -s err
echo 'configure and hostname: PASS'
