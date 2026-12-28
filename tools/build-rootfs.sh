#!/bin/bash
#
# build-rootfs.sh — Build the Aegis root filesystem ext2 image
#
# Reads rootfs.manifest for binary mappings and copies the rootfs/ skeleton.
# Single source of truth: add a binary to rootfs.manifest, done.
#
set -euo pipefail
source "$(dirname "$0")/build-env.sh"
ext2_build_env

ROOTFS_IMG="${1:?Usage: build-rootfs.sh <output.img> [--tests SUITE | wallpaper.raw logo.raw]}"
suite=
gpu_test=
context_cpu=
if [[ ${2:-} == --tests ]]; then
    [[ $# == 3 && $3 =~ ^(diagnostics|selftest|compute|transformer|transformer-nvidia|transformer-context|transformer-context-cpu|transformer-latency|transformer-chat|transformer-capacity|soak|ffsmoke)$ ]] ||
        { echo 'Expected a test suite: diagnostics, selftest, compute, transformer, transformer-nvidia, transformer-context, transformer-context-cpu, transformer-latency, transformer-chat, transformer-capacity, soak or ffsmoke' >&2; exit 2; }
    suite=$3
    case "$suite" in
        transformer-context-cpu) suite=transformer; context_cpu=1 ;;
        transformer-context) suite=transformer; gpu_test=user/bin/story/storycontext.elf ;;
        transformer-latency) suite=transformer; gpu_test=user/bin/story/storylatency.elf ;;
        transformer-nvidia) suite=transformer; gpu_test=user/bin/story/storytest-gpu.elf ;;
        transformer-capacity) gpu_test=user/bin/story/storycapacity.elf ;;
    esac
    set -- "$ROOTFS_IMG"
fi
WALLPAPER_RAW="${2:-}"
LOGO_RAW="${3:-}"

# Profile selects which manifests + skeleton trees compose the image:
#   desktop (default): base + graphical (compositor, toolkit, GUI apps, fonts)
#   server:            base only — no graphical stack, no fonts/wallpaper
PROFILE="${AEGIS_PROFILE:-desktop}"
if [[ "$PROFILE" == server ]]; then
    SKELETONS=("rootfs")
    MANIFESTS=("rootfs.manifest")
    WANT_ASSETS=0
else
    SKELETONS=("rootfs" "rootfs-desktop")
    MANIFESTS=("rootfs.manifest" "rootfs.desktop.manifest")
    WANT_ASSETS=1
fi
echo "[rootfs] profile: $PROFILE  (skeletons: ${SKELETONS[*]})"

# A test executable, its capability policy and any Vigil service must
# travel together. Service names need not match executable names (stresssoak).
declare -A omitted=()
for manifest in "${MANIFESTS[@]}"; do
    while read -r src dest group rest; do
        [[ -n $src && $src != \#* ]] || continue
        [[ $group != \#* ]] || group=
        if [[ $suite == transformer-chat && $group == transformer ]]; then
            continue
        fi
        # Capacity uses only the existing test service, without model files.
        if [[ $suite == transformer-capacity && $group == transformer && $dest == /bin/storytest ]]; then
            continue
        fi
        case "$group" in
            ''|"$suite") ;;
            diagnostics|selftest|compute|transformer|transformer-chat|soak|ffsmoke) omitted["$dest"]=1 ;;
            *) echo "Unknown test profile: $group ($manifest)" >&2; exit 1 ;;
        esac
    done < "$manifest"
done

skip_fixture() {
    local path=$1 dir
    case "$path" in
        */etc/aegis/caps.d/*) [[ -n ${omitted[/bin/${path##*/}]:-} ]] ;;
        */etc/vigil/services/*)
            dir=${path%/*}
            [[ -d $path ]] && dir=$path
            [[ -f $dir/run && -n ${omitted[$(<"$dir/run")]:-} ]] ;;
        *) return 1 ;;
    esac
}

# cap_policy grants by these builtin path anchors, while ext2 records their
# protected inodes at MOUNT. They must exist even in a profile with no payload
# beneath them (notably /apps on server); creating them after boot is too late.
BUILTIN_GRANT_ANCHORS=("/bin" "/sbin" "/apps")
for SK in "${SKELETONS[@]}"; do
    for anchor in "${BUILTIN_GRANT_ANCHORS[@]}"; do
        entry="$SK$anchor"
        if [[ -e "$entry" || -L "$entry" ]]; then
            if [[ -L "$entry" || ! -d "$entry" ]]; then
                echo "[rootfs] FATAL: granting anchor must be a real directory: $entry" >&2
                exit 1
            fi
        fi
    done
done

# 44 MiB LOGICAL rootfs ext2 (512-byte sectors), but the image is TRUNCATED to
# its last non-zero block before shipping (see the truncate step at the end), so
# the ISO carries only the used prefix — NOT the trailing
# zero free blocks. The kernel zero-extends the ramdisk back to this full 44 MiB
# in RAM at boot (ramdisk.c reads s_blocks_count from the ext2 superblock), so:
#   - the live system's free space costs RAM, not ISO bytes;
#   - build-install-media.py also re-expands the factory copy to this size.
# 4 KiB blocks are REQUIRED: with 1 KiB blocks a 44 MiB fs spans ~6 block groups
# and sparse_super scatters backup superblocks into the tail (~24/40 MiB), so the
# tail wouldn't be zero and couldn't be truncated. 4 KiB blocks -> one block
# group (cap 128 MiB) -> no tail backups -> trailing bytes are all zero.
# P1_SECTORS (LOGICAL size) must stay in lockstep with the Makefile.
P1_SECTORS=90112
# Disposable model media never enter the installer. Leave 40 MiB for
# userland, reference scores, ext2 metadata and free space on larger images.
if [[ $suite == transformer || $suite == transformer-chat ]]; then
    model_bytes=$(wc -c < build/transformer/model.gguf)
    mib=$(( (model_bytes + 1048575) / 1048576 + 40 ))
    if (( mib < 112 )); then mib=112; fi
    P1_SECTORS=$(( mib * 2048 ))
fi
DEBUGFS="${DEBUGFS:-/sbin/debugfs}"
MKE2FS="${MKE2FS:-/sbin/mke2fs}"

# ── Create empty ext2 image ──────────────────────────────────────────────────
rm -f "$ROOTFS_IMG"
dd if=/dev/zero of="$ROOTFS_IMG" bs=1048576 count=$((P1_SECTORS / 2048)) 2>/dev/null
# Keep inode tables proportional to an OS image, not mke2fs's tiny-filesystem
# default (which spent roughly a quarter of every added group on inodes). 32 KiB
# per inode leaves >1400 inodes in this one-group live image. Reserve the
# group table for 2 TiB (536870912 4 KiB blocks) before populating it.
# debugfs write/mkdir use the libext2fs clock for all inode times, including
# ctime and crtime. No need to touch source files or copy host metadata.
"$MKE2FS" -q -t ext2 -F -b 4096 -i 32768 -L aegis-root \
    -U a3ad67a6-3618-4a80-b67f-5dd625bd5b55 \
    -E resize=536870912,hash_seed=b251dd2c-c7d1-4751-82c0-7dfe52d69c4c "$ROOTFS_IMG"

# ── Helper: batch debugfs commands ───────────────────────────────────────────
debugfs_run() {
    local out
    out="$("$DEBUGFS" -w "$ROOTFS_IMG" <<< "$1" 2>&1)"
    if echo "$out" | grep -qiE "could not allocate|no space left"; then
        echo "[rootfs] FATAL: ext2 image out of space writing: $1" >&2
        echo "[rootfs] grow P1_SECTORS (Makefile + tools/build-rootfs.sh)" >&2
        exit 1
    fi
}

# Track which directories we've already created
declare -A CREATED_DIRS

ensure_dir() {
    local dir="$1"
    if [[ -n "${CREATED_DIRS[$dir]:-}" ]]; then
        return
    fi
    # Ensure parent exists first
    local parent
    parent="$(dirname "$dir")"
    if [[ "$parent" != "/" && "$parent" != "." ]]; then
        ensure_dir "$parent"
    fi
    debugfs_run "mkdir $dir"
    CREATED_DIRS["$dir"]=1
}

# The kernel serves the contents, but readdir("/") comes from ext2. Give
# ls and shell completion a directory entry for each virtual mount.
for mount in /dev /proc /run /tmp; do
    ensure_dir "$mount"
done

# Unconditional across server and desktop, before skeleton/manifests are copied.
for anchor in "${BUILTIN_GRANT_ANCHORS[@]}"; do
    ensure_dir "$anchor"
    debugfs_run "set_inode_field $anchor mode 040755
set_inode_field $anchor uid 0
set_inode_field $anchor gid 0"
done

validate_grant_anchors() {
    local anchor details
    for anchor in "${BUILTIN_GRANT_ANCHORS[@]}"; do
        # debugfs can exit successfully after an invalid command or missing
        # lookup. Require a real directory inode, not just command success.
        if ! details="$("$DEBUGFS" -R "stat $anchor" "$ROOTFS_IMG" 2>&1)" ||
           ! grep -qE 'Inode:[[:space:]]+[1-9][0-9]*[[:space:]]+Type:[[:space:]]+directory([[:space:]]|$)' <<< "$details"; then
            echo "[rootfs] FATAL: missing/non-directory granting anchor in image: $anchor" >&2
            echo "$details" >&2
            exit 1
        fi
    done
}

# ── Copy skeleton directory tree ─────────────────────────────────────────────
# Walk the rootfs/ skeleton and replicate its structure + files into the image.
echo "[rootfs] Copying skeleton..."

# First pass: create all directories (across every skeleton tree in the profile)
for SK in "${SKELETONS[@]}"; do
    while IFS= read -r -d '' dir; do
        rel="${dir#$SK}"
        [[ -z "$rel" ]] && continue
        skip_fixture "$dir" && continue
        ensure_dir "$rel"
    done < <(find "$SK" -type d -print0 | sort -z)
done

# Second pass: copy all files. /etc/motd and /etc/lorica-version carry the
# __LORICA_VERSION__ placeholder (single source of truth: LORICA_VERSION,
# exported by the Makefile from the top-level VERSION file — deliberately NOT
# named AEGIS_VERSION, see the Makefile's comment) — substitute it at pack
# time so the login banner AND any component reading /etc/lorica-version
# (e.g. lumen's About window, which used to show its own component version
# instead of the actual LoricaOS release) always match the real version.
SUBST_TMP=""
for SK in "${SKELETONS[@]}"; do
    while IFS= read -r -d '' file; do
        rel="${file#$SK}"
        skip_fixture "$file" && continue
        if [[ -n $gpu_test && ( $rel == /etc/aegis/caps.d/story || $rel == /etc/aegis/caps.d/storytest ) ]]; then
            file=tools/transformer/gpu.policy
        fi
        if [[ "$rel" == "/etc/motd" || "$rel" == "/etc/lorica-version" ]]; then
            SUBST_TMP="$(mktemp)"
            sed "s/__LORICA_VERSION__/${LORICA_VERSION:-untracked}/g" "$file" > "$SUBST_TMP"
            debugfs_run "write $SUBST_TMP $rel"
            rm -f "$SUBST_TMP"
        else
            debugfs_run "write $file $rel"
        fi
    done < <(find "$SK" -type f -print0 | sort -z)
done

# ── Process manifest: copy binaries ─────────────────────────────────────────
echo "[rootfs] Installing binaries from manifest..."

# Strip ELF binaries at packaging time. Build-tree originals stay unstripped
# (debugging / incremental rebuilds untouched); a stripped temp copy is what
# goes into the image. Non-ELF files (e.g. the curl stub shell script) make
# strip fail — fall back to writing the original.
STRIP_TOOL="$(command -v x86_64-linux-gnu-strip || command -v strip || true)"
STAGE_DIR="$(mktemp -d)"
trap 'rm -rf "$STAGE_DIR"' EXIT

CMDS=""
CHMOD_CMDS=""

while IFS= read -r line; do
    # Strip comments and blank lines
    line="${line%%#*}"
    read -r src dest group <<< "$line"
    [[ -n $src && -z ${omitted[$dest]:-} ]] || continue

    if [[ -n $context_cpu && $dest == /bin/storytest ]]; then
        src=user/bin/story/storycontext-cpu.elf
    elif [[ $suite == transformer-chat && $dest == /bin/storytest ]]; then
        src=user/bin/story/storychat.elf
    elif [[ -n $gpu_test && $dest == /bin/storytest ]]; then
        src=$gpu_test
    fi
    if [[ ! -s "$src" ]]; then
        # The signed example is optional on builders without a private key.
        case "$src" in build/herald-sample.hpkg|build/herald-sample.hpkg.sig) continue ;; esac
        echo "[rootfs] missing or empty required input: $src" >&2
        exit 1
    fi

    # Ensure parent directory exists
    dest_dir="$(dirname "$dest")"
    ensure_dir "$dest_dir"

    # Strip executables/libraries into the staging dir before writing
    write_src="$src"
    if [[ -n "$STRIP_TOOL" && ( "$dest" == /bin/* || "$dest" == /lib/* || "$dest" == /apps/* ) ]]; then
        stripped="$STAGE_DIR/$(basename "$dest")"
        if "$STRIP_TOOL" -o "$stripped" "$src" 2>/dev/null; then
            write_src="$stripped"
        fi
    fi

    # Queue the write
    debugfs_run "write $write_src $dest"

    # Auto-chmod executables in /bin, /lib and /apps bundles
    if [[ "$dest" == /bin/* || "$dest" == /lib/* || "$dest" == /apps/* ]]; then
        CHMOD_CMDS+="set_inode_field $dest mode 0100755\n"
    fi
done < <(cat "${MANIFESTS[@]}")

# /lib/libc.so is a symlink to the dynamic linker — one copy on disk instead
# of two. PT_INTERP in every dynamic binary is /lib/ld-musl-x86_64.so.1 (the
# real file), so the kernel's exec hot path never depends on symlink
# resolution; the kernel's ext2 follows absolute symlinks (Phase 41) for
# anything that does open /lib/libc.so. Target is < 60 chars → debugfs
# creates a fast symlink, which ext2_read_symlink_target handles.
debugfs_run "symlink /lib/libc.so /lib/ld-musl-x86_64.so.1"

# Defense-in-depth: the admin-elevation credential hash is owner-only (0600).
# The real protection is the kernel CAP_KIND_AUTH read-gate (vfs.c / sys_file.c,
# inode recorded as s_admin_ino in ext2.c), which survives a bad file mode; this
# 0600 is belt-and-suspenders so a non-AUTH reader is denied even before the
# gate. Only added if the file was actually written into the image.
if [[ -e rootfs/etc/aegis/admin ]]; then
    CHMOD_CMDS+="set_inode_field /etc/aegis/admin mode 0100600\n"
fi

# Batch chmod
if [[ -n "$CHMOD_CMDS" ]]; then
    echo "[rootfs] Setting permissions..."
    printf "$CHMOD_CMDS" | "$DEBUGFS" -w "$ROOTFS_IMG" >/dev/null 2>&1
fi

# ── Optional graphical assets (DESKTOP profile only) ─────────────────────────
# Logo/wallpaper raws and TTF fonts exist only for the GUI greeter + Glyph text
# rendering. A server image has no compositor and uses the kernel's built-in
# console font, so it ships none of these.
ensure_dir "/usr"
ensure_dir "/usr/share"

if [[ "$WANT_ASSETS" == 1 ]]; then
    for raw_file in "$WALLPAPER_RAW" "$LOGO_RAW"; do
        if [[ -n "$raw_file" && -f "$raw_file" && -s "$raw_file" ]]; then
            name="$(basename "$raw_file")"
            debugfs_run "write $raw_file /usr/share/$name"
        fi
    done

    ensure_dir "/usr/share/fonts"
    for ttf in assets/LoricaSans-Regular.ttf assets/LoricaMono-Regular.ttf; do
        [[ -s "$ttf" ]] || { echo "[rootfs] missing $ttf" >&2; exit 1; }
        debugfs_run "write $ttf /usr/share/fonts/${ttf##*/}"
    done
fi

# ── Pre-seed the herald installed-package database (DESKTOP profile only) ─────
# The desktop image ships the graphical stack as a set of herald packages
# (tools/build-component-pkgs.sh) and records them as installed, so `herald list`
# on the live/installed desktop shows the whole stack — standard distro image
# practice (seed the package db at build time). build/pkgs/herald-db is
# id<TAB>version<TAB>exec<TAB>sha256, one line per component + the desktop meta.
# A server image skips this, so its `herald list` is empty.
if [[ "$PROFILE" == desktop && -f build/pkgs/herald-db ]]; then
    ensure_dir "/etc/aegis/herald"
    debugfs_run "write build/pkgs/herald-db /etc/aegis/herald/db"
    echo "[rootfs] seeded herald db ($(grep -c . build/pkgs/herald-db) packages)"
fi

# NOTE: no kernel copy in the rootfs. The installed system boots the kernel
# from the FAT ESP (esp.img carries boot/aegis.elf; see the Makefile $(ESP_IMG)
# rule and gen-limine-conf.sh installed mode) — a rootfs /boot/aegis.elf would
# be dead weight inside this LOGICAL 44 MiB image.

# Check the final assembled layout, including any manifest/skeleton conflicts,
# before truncation/publication. No anchor may be a symlink or ordinary file.
validate_grant_anchors

# ── Truncate trailing zero blocks ────────────────────────────────────────────
# The fs is one block group (4 KiB blocks) so it has no backup superblocks in
# the tail; everything past the last used block is zero. Drop those zeros so the
# ISO carries only the used prefix. The kernel (kernel/drivers/ramdisk.c)
# reads s_blocks_count from the superblock and zero-extends the ramdisk back to
# the full 44 MiB in RAM — byte-identical to the untruncated image. The 4 KiB
# round-up keeps a whole final block; the superblock (at byte 1024) is never in
# the tail, so the kernel always recovers the true size.
python3 - "$ROOTFS_IMG" <<'PYEOF'
import os, sys
path = sys.argv[1]
# The kernel restores a truncated ext2 tail up to 256 MiB. Ship the
# complete larger test image so the device always covers every block.
if os.path.getsize(path) > 256 * 1024 * 1024:
    print("[rootfs] keeping complete large test filesystem")
    sys.exit(0)
data = open(path, 'rb').read()
i = len(data.rstrip(b'\0'))
size = max(4096, ((i + 4095) // 4096) * 4096)   # block-align, keep >= 1 block
os.truncate(path, size)
print(f"[rootfs] truncated {len(data)//1024} KiB -> {size//1024} KiB "
      f"(kernel zero-extends back to {len(data)//1024} KiB in RAM)")
PYEOF

echo "[rootfs] Done: $ROOTFS_IMG"
