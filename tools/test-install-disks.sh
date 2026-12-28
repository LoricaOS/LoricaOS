#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
lib="$root/user/lib/libinstall"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM

# Keep assertions active even if the host compiler defaults to release flags.
set -- -std=c99 -D_DEFAULT_SOURCE -UNDEBUG -Wall -Wextra -Werror -I"$lib"

# No host filesystem operations. Redirect the calls in first_boot.h too.
${CC:-cc} "$@" -D_DARWIN_C_SOURCE -Dsync=test_sync -Dunlink=test_unlink \
    -Drmdir=test_rmdir -Daccess=test_access \
    "$root/tools/install-disks-test.c" "$lib/disks.c" \
    -o "$tmp/test"
"$tmp/test"

# Exercise copy.c with in-memory block I/O, including read-back corruption.
${CC:-cc} "$@" "$root/tools/install-copy-test.c" "$lib/disks.c" -o "$tmp/copy"
"$tmp/copy"

${CC:-cc} "$@" "$root/tools/install-gpt-test.c" -o "$tmp/gpt"
"$tmp/gpt"

# Run the graphical event loop and text prompts with real target selection,
# a fake display server, and no reboot, disk or account operations.
${CC:-cc} "$@" -D_DARWIN_C_SOURCE -I"$root/user/lib/glyph" \
    "$root/tools/install-ui-test.c" "$lib/disks.c" -o "$tmp/ui"
"$tmp/ui" 2>"$tmp/log" || { cat "$tmp/log" >&2; exit 1; }
text_install() {
    printf '%b' "$3" | "$tmp/ui" "$1" "$2" "${4:-131072}" >"$tmp/output" 2>"$tmp/log" ||
        { cat "$tmp/log" >&2; exit 1; }
    if [ "$2" -gt 0 ]; then
        grep -q 'Installation complete' "$tmp/output"
    elif grep -q 'Installation complete' "$tmp/output"; then
        exit 1
    fi
}
answers='user\npw\npw\nadmin\nadmin\n'
text_install 1 0 ''
text_install 1 0 'n\n'
text_install 2 0 'x\n'
text_install 2 0 '\n'
text_install 1 0 "y\n${answers}nope\n"
text_install 1 -1 "y\n${answers}yes\n"
text_install 1 1 "yes\n${answers}\n"
text_install 2 2 "0\n${answers}No\n"
text_install 2 3 "1\n${answers}yes\n"
grep -Fq 'nvme0: 1048576 blocks of 512 bytes (512 MiB)' "$tmp/output"
grep -Fq 'scsi0: 65536 blocks of 4096 bytes (256 MiB)' "$tmp/output"
text_install -1 0 ''
grep -Fq 'Cannot list disks' "$tmp/output"
text_install 0 0 ''
grep -Fq 'No suitable disk' "$tmp/output"
text_install 1 0 '' 0
grep -Fq 'invalid installation image' "$tmp/output"
# A single 512-byte sector over the limit removes only the undersized disk.
text_install 2 1 "y\n${answers}yes\n" 505817
if grep -Fq 'scsi0' "$tmp/output"; then exit 1; fi
text_install 1 0 "y\n${answers}yes\n" 1030112
grep -Fq 'No disk has room' "$tmp/output"
if grep -Fq 'Username' "$tmp/output"; then exit 1; fi
# At the exact limit, keep the disk available only for an explicit opt-out.
text_install 1 0 "y\n${answers}yes\n" 1030111
grep -Fq '[unencrypted only]' "$tmp/output"
grep -Fq 'Not enough space' "$tmp/output"
text_install 1 2 "y\n${answers}no\n" 1030111
text_install 1 1 "y\n${answers}yes\n" 1030103
echo 'Text installer exit statuses passed'
