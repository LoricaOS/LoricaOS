#!/bin/sh
# Run on Linux. Never mount or modify the user's registered distribution.
set -eu
test "$(uname -s)" = Linux || { echo "Requires Linux" >&2; exit 2; }
lsa=${1:?usage: $0 /path/to/host/lsa /path/to/trusted-distro.tar.gz}
archive=${2:?missing LSA distribution archive}
case "$lsa" in /*) ;; *) lsa="$PWD/$lsa";; esac
case "$archive" in /*) ;; *) archive="$PWD/$archive";; esac
test -x "$lsa" && test -f "$archive" || exit 2
export LSA_NET=0 LSA_BACKEND="${LSA_BACKEND:-firecracker}"
export LSA_FIRECRACKER="${LSA_FIRECRACKER:-$HOME/.lsa/firecracker}"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export LSA_HOME="$tmp"
cd "$tmp"
mkdir -p distros/loricaos
tar -xzf "$archive" -C distros/loricaos kernel.elf rootfs.img distro.conf
echo "LSA $LSA_BACKEND on $(uname -srm)"
sha256sum "$archive" "$lsa"
"$lsa" list
printf 'hello from Linux\n' > input
"$lsa" cp input loricaos:/etc/lsa-input
"$lsa" sh -c 'cat /etc/lsa-input > /etc/lsa-copy'
"$lsa" cat /etc/lsa-copy > readback
grep -qx 'hello from Linux' readback
status=0
"$lsa" sh -c 'exit 23' || status=$?
test "$status" = 23 || { echo "Expected 23, got $status" >&2; exit 1; }
"$lsa" cp loricaos:/etc/lsa-copy output
cmp input output
echo "LSA: PASS (three boots, host statuses 0 and 23, copy in, guest write, restart, copy out)"
