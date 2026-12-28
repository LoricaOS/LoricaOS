#!/usr/bin/env bash
# Layer the verified component packages, local installer and Herald database
# onto a copy of the server base. The package overlay remains read-only.
set -euo pipefail
cd "$(dirname "$0")/.."

OUT="${1:?usage: assemble-desktop-rootfs.sh <out.img>}"
PROFILE=desktop
SERVER=build/rootfs-server.img
OVERLAY=build/desktop-overlay
DB=build/desktop-overlay.db
GUI_ELF=user/bin/gui-installer/gui-installer.elf
GUI_INI=rootfs-desktop/apps/gui-installer/app.ini
GUI_CAPS=rootfs-desktop/etc/aegis/caps.d/gui-installer
source tools/rootfs-common.sh
ext2_build_options desktop

check_anchor_sources rootfs-desktop "$OVERLAY"
for file in "$SERVER" "$OVERLAY/bin/lumen" "$OVERLAY/bin/bastion" "$DB" "$GUI_ELF" "$GUI_INI" "$GUI_CAPS"; do
    if [[ ! -f "$file" || ! -s "$file" || -L "$file" ]]; then
        echo "[assemble] expected a non-empty regular file at $file. Run 'make rootfs' to prepare the desktop." >&2
        exit 1
    fi
done
if ! grep -q $'^desktop\t' "$DB" || ! grep -q $'^loricaos-release\t' "$DB"; then
    echo "[assemble] incomplete $DB. Run 'make rootfs' to refresh the desktop metadata." >&2
    exit 1
fi
if [[ "$OUT" -ef "$SERVER" ]]; then
    echo "[assemble] desktop output must differ from $SERVER" >&2
    exit 1
fi

begin_image
cp "$SERVER" "$ROOTFS_IMG"
truncate -s 48M "$ROOTFS_IMG"
e2fsck -fy "$ROOTFS_IMG" >/dev/null || [[ $? == 1 ]]  # 1 = errors corrected
resize2fs "$ROOTFS_IMG" 48M >/dev/null
if [[ -n ${SOURCE_DATE_EPOCH:-} ]]; then
    # e2fsck records wall time even with a fixed build epoch.
    printf 'set_super_value lastcheck @%s\nset_super_value uuid %s\n' \
        "$SOURCE_DATE_EPOCH" "$EXT2_UUID" >> "$COMMANDS"
fi

# Stage the replacement fonts and legacy aliases separately. Skip only the
# corresponding package files, leaving any additional packaged fonts intact.
bash tools/stage-desktop-fonts.sh "$STAGE_DIR/fonts"
find "$OVERLAY" -type f -print0 | LC_ALL=C sort -z > "$STAGE_DIR/overlay"
while IFS= read -r -d '' file; do
    dest="${file#"$OVERLAY"}"
    mode=0100644
    case "$dest" in
        /usr/share/fonts/*) [[ -f "$STAGE_DIR/fonts/${dest#/usr/share/fonts/}" ]] && continue ;;
        /bin/*) mode=0100755 ;;
        /apps/*) [[ "$dest" != *.ini ]] && mode=0100755 ;;
    esac
    write_file "$file" "$dest" "$mode"
done < "$STAGE_DIR/overlay"
for font in "$STAGE_DIR"/fonts/*.ttf; do
    write_file "$font" "/usr/share/fonts/${font##*/}" 0100644
done

# The live-only installer is built in-tree, outside the Herald packages.
tmpelf="$STAGE_DIR/gui-installer"
"$STRIP" -o "$tmpelf" "$GUI_ELF" 2>/dev/null || cp "$GUI_ELF" "$tmpelf"
write_file "$tmpelf" "/apps/gui-installer/gui-installer" 0100755
write_file "$GUI_INI" "/apps/gui-installer/app.ini" 0100644
write_file "$GUI_CAPS" "/etc/aegis/caps.d/gui-installer" 0100644
write_file "$DB" "/etc/aegis/herald/db" 0100644

# Make sets AUTOLOGIN=live for the live ISO. The installer removes it before copying.
if [[ -n "${AUTOLOGIN:-}" ]]; then
    printf '%s\n' "$AUTOLOGIN" > "$STAGE_DIR/autologin"
    write_file "$STAGE_DIR/autologin" "/etc/aegis/autologin" 0100644
fi
finish_image
