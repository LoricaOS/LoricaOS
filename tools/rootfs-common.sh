# Shared ext2 writer for the server base and the desktop overlay.
# Only publish an image once every command and the final inode checks pass.
DEBUGFS="${DEBUGFS:-debugfs}"
STRIP="${STRIP_TOOL:-$(command -v x86_64-linux-gnu-strip || command -v strip || true)}"
BUILTIN_GRANT_ANCHORS=(/bin /sbin /apps)
declare -A CREATED_DIRS

# A fixed build time alone still leaves mke2fs's random UUID and directory
# hash seed. Derive both from the image name and epoch, never the build path.
ext2_build_options() {
    EXT2_OPTIONS=()
    [[ -n ${SOURCE_DATE_EPOCH:-} ]] || return 0
    if [[ ! $SOURCE_DATE_EPOCH =~ ^[0-9]{1,10}$ ]] || (( 10#$SOURCE_DATE_EPOCH > 2147483647 )); then
        echo "[rootfs] expected SOURCE_DATE_EPOCH in 0..2147483647" >&2
        exit 2
    fi
    # Older e2fsprogs uses E2FSPROGS_FAKE_TIME. Zero means "now" to debugfs.
    export TZ=UTC LC_ALL=C
    SOURCE_DATE_EPOCH=$((10#$SOURCE_DATE_EPOCH))
    if (( SOURCE_DATE_EPOCH == 0 )); then SOURCE_DATE_EPOCH=1; fi
    export E2FSPROGS_FAKE_TIME=$SOURCE_DATE_EPOCH
    EXT2_UUID=$(python3 -c 'import sys, uuid; print(uuid.uuid5(uuid.NAMESPACE_URL, sys.argv[1]))' \
        "loricaos:$1:$SOURCE_DATE_EPOCH")
    EXT2_OPTIONS=(-U "$EXT2_UUID" -E "hash_seed=$EXT2_UUID")
}

check_anchor_sources() {
    local tree anchor entry
    for tree in "$@"; do
        for anchor in "${BUILTIN_GRANT_ANCHORS[@]}"; do
            entry="$tree$anchor"
            if [[ -L "$entry" || ( -e "$entry" && ! -d "$entry" ) ]]; then
                echo "[rootfs] granting anchor must be a real directory: $entry" >&2
                exit 1
            fi
        done
    done
}

begin_image() {
    STAGE_DIR="$(mktemp -d "${OUT}.XXXXXX")"
    trap 'rm -rf "$STAGE_DIR"' EXIT
    ROOTFS_IMG="$STAGE_DIR/root.ext2"
    COMMANDS="$STAGE_DIR/commands"
}

# A desktop inherits directories and can replace regular files from the base.
# Never suppress an error from mkdir, rm or write to accommodate these cases.
base_has() {
    [[ "$PROFILE" == desktop ]] || return 1
    local details
    details="$("$DEBUGFS" -R "stat \"$1\"" "$ROOTFS_IMG" 2>/dev/null)" || return 1
    [[ "$details" == *"Type: $2 "* ]]
}

ensure_dir() {
    local dir="$1"
    [[ -z "$dir" || "$dir" == / || -n "${CREATED_DIRS[$dir]:-}" ]] && return 0
    ensure_dir "${dir%/*}"
    if ! base_has "$dir" directory; then
        printf 'mkdir "%s"\n' "$dir" >> "$COMMANDS"
    fi
    CREATED_DIRS["$dir"]=1
}

write_file() {  # source, absolute destination, optional octal mode
    local src="$1" dest="$2" mode="${3:-}"
    ensure_dir "${dest%/*}"
    if base_has "$dest" regular; then
        printf 'rm "%s"\n' "$dest" >> "$COMMANDS"
    fi
    printf 'write "%s" "%s"\n' "$src" "$dest" >> "$COMMANDS"
    if [[ -n "$mode" ]]; then
        printf 'set_inode_field "%s" mode %s\n' "$dest" "$mode" >> "$COMMANDS"
    fi
}

finish_image() {
    local anchor details errors="$STAGE_DIR/errors"
    # debugfs returns success even after failed writes. The version banner is
    # the only expected stderr from a successful batch.
    if ! LC_ALL=C "$DEBUGFS" -w -f "$COMMANDS" "$ROOTFS_IMG" > /dev/null 2>"$errors" ||
       grep -qv '^debugfs [0-9]' "$errors"; then
        echo "[rootfs] failed to write $OUT" >&2
        cat "$errors" >&2
        exit 1
    fi
    for anchor in "${BUILTIN_GRANT_ANCHORS[@]}"; do
        if ! details="$("$DEBUGFS" -R "stat $anchor" "$ROOTFS_IMG" 2>&1)" ||
           ! grep -qE 'Inode:[[:space:]]+[1-9][0-9]*[[:space:]]+Type:[[:space:]]+directory([[:space:]]|$)' <<< "$details"; then
            echo "[rootfs] missing/non-directory granting anchor in image: $anchor" >&2
            echo "$details" >&2
            exit 1
        fi
    done

    # The kernel zero-extends the ramdisk to the ext2 block count. Ship only
    # through the last nonzero 4 KiB block, retaining the superblock.
    if [[ ${1:-trim} == trim ]]; then
        python3 - "$ROOTFS_IMG" <<'PYEOF'
import os, sys
path = sys.argv[1]
with open(path, 'rb') as image:
    used = len(image.read().rstrip(b'\0'))
os.truncate(path, max(4096, ((used + 4095) // 4096) * 4096))
PYEOF
    fi
    mv "$ROOTFS_IMG" "$OUT"
    echo "[rootfs] $PROFILE -> $OUT"
}
