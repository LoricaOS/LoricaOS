#!/usr/bin/env bash
# Build the LoricaOS server base. Direct desktop invocations use exactly the
# same package assembler as the Makefile, including its required inputs.
set -euo pipefail

if (( $# != 1 )); then
    echo "usage: AEGIS_PROFILE=server|desktop build-rootfs.sh <output.img>" >&2
    echo "Desktop wallpaper and logo come from the component packages." >&2
    exit 2
fi
OUT=$1
PROFILE="${AEGIS_PROFILE:-desktop}"
case "$PROFILE" in
    server) ;;
    desktop) exec "$BASH" "$(dirname "$0")/assemble-desktop-rootfs.sh" "$OUT" ;;
    *) echo "[rootfs] unknown AEGIS_PROFILE: $PROFILE" >&2; exit 2 ;;
esac
source "$(dirname "$0")/rootfs-common.sh"
ext2_build_options server
check_anchor_sources rootfs
begin_image

# 44 MiB logical ext2, one 4 KiB block group so no backup superblocks in
# the zero tail. 32 KiB per inode leaves >1400 inodes here and >180k at the
# installer's 16 GiB ceiling.
truncate -s 44M "$ROOTFS_IMG"
"${MKE2FS:-mke2fs}" -q -t ext2 -F -b 4096 -i 32768 -L aegis-root "${EXT2_OPTIONS[@]}" "$ROOTFS_IMG"

# The kernel records protected inodes at mount. Even a server without any
# /apps payload must already have all three real granting directories.
for anchor in "${BUILTIN_GRANT_ANCHORS[@]}"; do
    ensure_dir "$anchor"
    printf 'set_inode_field %s mode 040755\nset_inode_field %s uid 0\nset_inode_field %s gid 0\n' \
        "$anchor" "$anchor" "$anchor" >> "$COMMANDS"
done
ensure_dir /usr/share

# Copy the skeleton, including empty directories. Stamp both login and About
# with the OS release exported by the Makefile.
find rootfs -mindepth 1 \( -type d -o -type f \) -print0 | LC_ALL=C sort -z > "$STAGE_DIR/skeleton"
while IFS= read -r -d '' file; do
    dest="${file#rootfs}"
    if [[ -d "$file" ]]; then
        ensure_dir "$dest"
    elif [[ "$dest" == /etc/aegis/caps.d/configure ]]; then
        # Only the separate arm64 build ships the configurator.
        continue
    elif [[ "$dest" == /etc/motd || "$dest" == /etc/lorica-version ]]; then
        stamped="$STAGE_DIR/${file##*/}"
        sed "s/__LORICA_VERSION__/${LORICA_VERSION:-untracked}/g" "$file" > "$stamped"
        write_file "$stamped" "$dest" 0100644
    elif [[ "$dest" == /etc/aegis/admin ]]; then
        # Owner-only in addition to the kernel's AUTH read gate.
        write_file "$file" "$dest" 0100600
    else
        write_file "$file" "$dest"
    fi
done < "$STAGE_DIR/skeleton"

# x86 ships a live account and no setup program. Close first boot before
# mounting the image. PID 1 cannot mutate the protected /etc/aegis tree.
printf '1\n' > "$STAGE_DIR/configured"
write_file "$STAGE_DIR/configured" /etc/aegis/configured 0100644

# Only test/demo fixtures may be absent. A missing system binary must fail
# the build, even when the script is called outside Make.
binary_index=0
while IFS= read -r line || [[ -n "$line" ]]; do
    read -r src dest extra <<< "${line%%#*}"
    [[ -z "$src" ]] && continue
    if [[ "$dest" != /* || -n "$extra" ]]; then
        echo "[rootfs] invalid rootfs.manifest entry: $line" >&2
        exit 1
    fi
    if [[ ! -f "$src" ]]; then
        case "$src" in
            build/herald-sample.hpkg|build/herald-sample.hpkg.sig|\
            user/bin/ffsmoke/ffsmoke.elf|build/ffsmoke-media/clip.mp4) continue ;;
        esac
        echo "[rootfs] missing manifest input: $src" >&2
        exit 1
    fi

    # Keep the build tree intact. Non-ELF inputs such as the curl script
    # retain their original contents if strip does not recognize them.
    mode=""
    if [[ "$dest" == /bin/* || "$dest" == /lib/* || "$dest" == /apps/* ]]; then
        mode=0100755
        stripped="$STAGE_DIR/stripped-$((++binary_index))"
        if [[ -n "$STRIP" ]] && "$STRIP" -o "$stripped" "$src" 2>/dev/null; then
            src="$stripped"
        fi
    fi
    write_file "$src" "$dest" "$mode"
done < rootfs.manifest

# PT_INTERP points at the real file. A fast symlink avoids a second libc.
echo 'symlink /lib/libc.so /lib/ld-musl-x86_64.so.1' >> "$COMMANDS"
finish_image
