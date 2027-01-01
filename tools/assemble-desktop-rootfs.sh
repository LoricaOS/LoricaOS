#!/usr/bin/env bash
# assemble-desktop-rootfs.sh — build the desktop rootfs by ASSEMBLING fetched
# component packages, not by compiling graphical source.
#
#   desktop rootfs = server base
#                  + the fetched component overlay (build/desktop-overlay/)
#                  + the in-tree gui-installer (the live-only installer, not peeled)
#                  + a pre-seeded herald db (build/desktop-overlay.db)
#
# The overlay comes from tools/fetch-components.sh (the per-component repos'
# released .hpkgs). The kernel zero-extends the ramdisk to the ext2 superblock's
# block count, so we grow the fs to a fixed logical size and let trailing zeros
# be truncated for the ISO.
set -eu
source "$(dirname "$0")/build-env.sh"
ext2_build_env
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"

OUT="${1:?usage: assemble-desktop-rootfs.sh <out.img> [--candidate|--candidate-light|--rehearsal|--preview|--creator|--soak]}"
SERVER=build/rootfs-server.img
OVERLAY=build/desktop-overlay
if [[ $# == 2 && ( $2 == --candidate || $2 == --candidate-light ) ]]; then
    OVERLAY=build/desktop-candidate/desktop-overlay
elif [[ $# == 2 && $2 == --creator ]]; then
    OVERLAY=build/creator/desktop-overlay
elif [[ $# == 2 && $2 == --rehearsal ]]; then
    OVERLAY=build/desktop-rehearsal/desktop-overlay
elif [[ $# == 2 && $2 == --preview ]]; then
    OVERLAY=build/desktop-preview/desktop-overlay
elif [[ $# == 2 && $2 == --soak ]]; then
    SERVER=build/rootfs-soak.img
elif [ "$#" -ne 1 ]; then
    echo "assemble: expected <out.img> [--candidate|--candidate-light|--rehearsal|--preview|--creator|--soak]" >&2
    exit 2
fi
DB=$OVERLAY.db
GUI_ELF=user/bin/gui-installer/gui-installer.elf
GUI_INI=rootfs-desktop/apps/gui-installer/app.ini
GUI_CAPS=rootfs-desktop/etc/aegis/caps.d/gui-installer
DEBUGFS="${DEBUGFS:-debugfs}"
STRIP="${STRIP_TOOL:-$(command -v x86_64-linux-gnu-strip || command -v strip || true)}"
FS_KIB=49152   # 48 MiB logical fs (kernel zero-extends to this in RAM)

[ -f "$SERVER" ]  || { echo "assemble: need $SERVER (build the server rootfs first)" >&2; exit 1; }
[ -d "$OVERLAY" ] || { echo "assemble: need $OVERLAY (run fetch-components.sh first)" >&2; exit 1; }
[ -f "$GUI_ELF" ] || { echo "assemble: need $GUI_ELF (build gui-installer first)" >&2; exit 1; }
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

# Server base, grown so there's room for the graphical overlay.
cp "$SERVER" "$OUT"
truncate -s "${FS_KIB}K" "$OUT"
e2fsck -fy "$OUT" >/dev/null 2>&1 || true
resize2fs "$OUT" "${FS_KIB}K" >/dev/null 2>&1 || { echo "assemble: resize2fs failed" >&2; exit 1; }

declare -A MKDIRD
ensure_dir() {
    local d="$1"
    [ -n "${MKDIRD[$d]:-}" ] && return
    local p; p="$(dirname "$d")"
    if [ "$p" != "/" ] && [ "$p" != "." ]; then ensure_dir "$p"; fi
    $DEBUGFS -w -R "mkdir $d" "$OUT" >/dev/null 2>&1 || true
    MKDIRD["$d"]=1
}
write_file() {   # <src> <dest-abs> <octal-mode>
    local src="$1" dest="$2" mode="$3"
    ensure_dir "$(dirname "$dest")"
    $DEBUGFS -w -R "rm $dest" "$OUT" >/dev/null 2>&1 || true
    $DEBUGFS -w -R "write $src $dest" "$OUT" >/dev/null 2>&1
    $DEBUGFS -w -R "set_inode_field $dest mode $mode" "$OUT" >/dev/null 2>&1
    # debugfs can return success even when an operation failed (e.g. the
    # overlay exhausted the image). Check the file, not just the tool.
    # Use the existing pipe. Reopening /dev/stdout for dump fails on macOS.
    if ! $DEBUGFS -R "cat $dest" "$OUT" 2>"$tmp/debugfs.log" |
            cmp -s "$src" -; then
        echo "[assemble] payload verification failed: $dest" >&2
        cat "$tmp/debugfs.log" >&2
        exit 1
    fi
}

# 1. The fetched component overlay. Icons and manifests are data, not programs.
n=0
while IFS= read -r f; do
    rel="${f#"$OVERLAY"/}"; dest="/$rel"; mode=0100644
    case "$dest" in
        /bin/*)  mode=0100755 ;;
        /apps/*/*.ini|/apps/*/icon.png) ;;
        /apps/*) mode=0100755 ;;
    esac
    write_file "$f" "$dest" "$mode"
    n=$((n+1))
done < <(find "$OVERLAY" -type f | sort)
echo "[assemble] wrote $n overlay files"

if [[ ${2:-} == --candidate-light ]]; then
    printf 'light=on\nanimations=off\n' > "$tmp/theme.conf"
    write_file "$tmp/theme.conf" /etc/aegis/theme.conf 0100644
fi

# Bastion plays the same Alpenglow cue on live media and installed desktops.
"$STRIP" -o "$tmp/startup-chime" user/bin/startup-chime/startup-chime.elf
write_file "$tmp/startup-chime" /bin/startup-chime 0100755
write_file rootfs-desktop/usr/share/startup.mp3 /usr/share/startup.mp3 0100644
for sound in rootfs-desktop/usr/share/loricaos/alpenglow/*.mp3; do
    write_file "$sound" "${sound#rootfs-desktop}" 0100644
done

# 2. gui-installer (built in-tree; the live-only installer, not a herald package).
tmpelf="$tmp/gui-installer"
"$STRIP" -o "$tmpelf" "$GUI_ELF" 2>/dev/null || cp "$GUI_ELF" "$tmpelf"
write_file "$tmpelf" "/apps/gui-installer/gui-installer" 0100755
write_file rootfs-desktop/usr/share/loricaos/The-Far-Shore.mp3 /usr/share/loricaos/The-Far-Shore.mp3 0100644
[ -f "$GUI_INI" ]  && write_file "$GUI_INI"  "/apps/gui-installer/app.ini"        0100644
[ -f "$GUI_CAPS" ] && write_file "$GUI_CAPS" "/etc/aegis/caps.d/gui-installer"     0100644

# Trusted, fixed-target disk administration stays on the installed desktop.
disk=user/bin/disk-utility/disk-utility.elf
"$STRIP" -o "$tmp/disks" "$disk" 2>/dev/null || cp "$disk" "$tmp/disks"
write_file "$tmp/disks" /apps/disk-utility/disk-utility 0100755
write_file rootfs-desktop/apps/disk-utility/app.ini /apps/disk-utility/app.ini 0100644
write_file rootfs-desktop/etc/aegis/caps.d/disk-utility /etc/aegis/caps.d/disk-utility 0100644

# This editor can only query state. Profile publication is a separate,
# fixed-target admin action in /bin/netprofile on both system profiles.
ipv4=user/bin/ipconfig/ipconfig.elf
"$STRIP" -o "$tmp/ipconfig" "$ipv4" 2>/dev/null || cp "$ipv4" "$tmp/ipconfig"
write_file "$tmp/ipconfig" /apps/ipconfig/ipconfig 0100755
write_file rootfs-desktop/apps/ipconfig/app.ini /apps/ipconfig/app.ini 0100644
write_file rootfs-desktop/etc/aegis/caps.d/ipconfig /etc/aegis/caps.d/ipconfig 0100644

# Keep legacy fallbacks, but leave optional bundles entirely to Herald:
# even before installation their future icon paths must be free.
for icon in rootfs-desktop/apps/*/icon.png; do
    [ -f "$icon" ] || continue
    id="$(basename "$(dirname "$icon")")"
    dest="${icon#rootfs-desktop}"
    if [ -f "$OVERLAY$dest" ] || grep -Fxq "lumen-$id" tools/catalog-extras.list; then
        dest="/usr/share/icons/lorica/$id.png"
        [ ! -e "$OVERLAY$dest" ] || continue
    fi
    write_file "$icon" "$dest" 0100644
done

# 3. Pre-seed the herald db (components + the desktop meta).
if [ -f "$DB" ]; then
    ensure_dir "/etc/aegis/herald"
    write_file "$DB" "/etc/aegis/herald/db" 0100644
    echo "[assemble] seeded herald db ($(grep -c . "$DB") packages)"
fi

# 4. Live desktop autologin. The separate installation template excludes it.
if [ -n "${AUTOLOGIN:-}" ]; then
    altmp="$tmp/autologin"; printf '%s\n' "$AUTOLOGIN" > "$altmp"
    ensure_dir "/etc/aegis"
    write_file "$altmp" "/etc/aegis/autologin" 0100644
    echo "[assemble] live autologin=$AUTOLOGIN (excluded from install template)"
fi

# Truncate trailing zero blocks (kernel re-expands from the superblock).
python3 - "$OUT" <<'PYEOF'
import os, sys
p = sys.argv[1]
i = len(open(p, 'rb').read().rstrip(b'\0'))
os.truncate(p, max(4096, ((i+4095)//4096)*4096))
PYEOF
echo "[assemble] desktop rootfs -> $OUT"
