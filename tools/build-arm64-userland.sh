#!/bin/bash
# Build the static ARM64 userland for the server and desktop filesystems.
#
# Toolchain approach
# ------------------
# musl.cc hosts only Linux x86_64-hosted aarch64 cross toolchains; there
# is no prebuilt tarball for macOS or linux-arm64 hosts. To stay portable
# and avoid Docker/crosstool-NG dependencies, we build musl-1.2.5 in-tree
# against the already-installed `aarch64-elf-gcc` bare-metal cross
# compiler (Homebrew on macOS; distro package on Linux). The resulting
# libc.a + CRT objects + headers form a usable sysroot for static musl
# programs. A small wrapper at build/musl-arm64/bin/aarch64-musl-gcc
# invokes aarch64-elf-gcc with the right -isystem / crt chain.
#
# Required tools on PATH:
#   aarch64-elf-gcc           (Homebrew: aarch64-elf-gcc; Debian: gcc-aarch64-linux-gnu OK too)
#   aarch64-elf-ar
#   aarch64-elf-ranlib
#   aarch64-elf-objcopy
#
# Usage:
#   bash tools/build-arm64-userland.sh           # build all OS blobs
#   bash tools/build-arm64-userland.sh sysroot   # refresh just the toolchain
#   bash tools/build-arm64-userland.sh vigil     # build a specific blob
#
# Outputs:
#   build/musl-arm64/usr/{include,lib}/…          (sysroot)
#   build/musl-arm64/bin/aarch64-musl-gcc         (compiler wrapper)
#   build/blobs-arm64/<name>.bin                  (stripped static ELF)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/.." && pwd)"
MUSL_VER="1.2.5"
MUSL_TAR="$REPO/references/musl-$MUSL_VER.tar.gz"
SYSROOT="$REPO/build/musl-arm64"
SYSROOT_USR="$SYSROOT/usr"
CC_WRAPPER="$SYSROOT/bin/aarch64-musl-gcc"
BLOB_OUT="$REPO/build/blobs-arm64"

# Cross toolchain prefix. Prefer the bare-metal aarch64-elf toolchain (Homebrew
# on macOS); fall back to the Linux-hosted aarch64-linux-gnu cross (Debian:
# gcc-aarch64-linux-gnu) — the same toolchain the kernel's Makefile.arm64 uses,
# so this builds on the CT117 build host too. Override with ARM64_CROSS=<prefix->.
if [ -n "${ARM64_CROSS:-}" ]; then
    CROSS="$ARM64_CROSS"
elif command -v aarch64-elf-gcc >/dev/null 2>&1; then
    CROSS="aarch64-elf-"
elif command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
    CROSS="aarch64-linux-gnu-"
else
    CROSS="aarch64-elf-"   # let check_toolchain print the install hint
fi
CROSS_CC="${CROSS}gcc"
CROSS_AR="${CROSS}ar"
CROSS_RANLIB="${CROSS}ranlib"
CROSS_STRIP="${CROSS}strip"

log() { echo "[build-arm64-userland] $*"; }

check_toolchain() {
    for bin in "$CROSS_CC" "$CROSS_AR" "$CROSS_RANLIB" "$CROSS_STRIP"; do
        if ! command -v "$bin" >/dev/null 2>&1; then
            echo "error: $bin not on PATH" >&2
            echo "Install a cross toolchain (Homebrew: \`brew install aarch64-elf-gcc\`," >&2
            echo "Debian/Ubuntu: \`apt install gcc-aarch64-linux-gnu binutils-aarch64-linux-gnu\`)." >&2
            echo "Auto-detected prefix: $CROSS  (override with ARM64_CROSS=<prefix->)." >&2
            exit 1
        fi
    done
    log "toolchain: ${CROSS}gcc"
}

build_musl_sysroot() {
    # A cached compiler wrapper may contain another checkout's paths.
    if [ -f "$SYSROOT_USR/lib/libc.a" ] \
       && [ -f "$SYSROOT_USR/lib/crt1.o" ] \
       && [ -f "$SYSROOT_USR/include/stdio.h" ]; then
        log "musl sysroot already present at $SYSROOT_USR — skipping build"
        return 0
    fi

    log "building aarch64 musl sysroot at $SYSROOT_USR"

    if [ ! -f "$MUSL_TAR" ]; then
        log "downloading musl $MUSL_VER"
        mkdir -p "$REPO/references"
        curl -fL -o "$MUSL_TAR.tmp" "https://musl.libc.org/releases/musl-$MUSL_VER.tar.gz"
        mv "$MUSL_TAR.tmp" "$MUSL_TAR"
    fi
    python3 - "$MUSL_TAR" "$REPO/tools/patch-musl-aegis.py" <<'PY'
import hashlib, runpy, sys
with open(sys.argv[1], "rb") as f:
    if hashlib.sha256(f.read()).hexdigest() != runpy.run_path(sys.argv[2])["TARBALL_SHA256"]:
        sys.exit("ARM64 musl tarball SHA256 mismatch")
PY

    local build_dir="$REPO/build/musl-arm64-obj"
    rm -rf "$build_dir"
    mkdir -p "$build_dir"
    tar -xzf "$MUSL_TAR" -C "$build_dir"
    local MUSL_SRC="$build_dir/musl-$MUSL_VER"
    cd "$build_dir"

    log "configuring musl for aarch64 (CC=$CROSS_CC)"
    "$MUSL_SRC/configure" \
        --target=aarch64-linux-musl \
        --prefix=/usr \
        --disable-shared \
        --enable-static \
        CC="$CROSS_CC" \
        CFLAGS="-O2 -ffreestanding -nostdinc"

    log "building musl (this takes ~2 minutes)"
    "${MAKE:-make}" -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)" \
        AR="$CROSS_AR" RANLIB="$CROSS_RANLIB" \
        > "$build_dir/build.log" 2>&1 || {
            echo "musl build failed — tail of $build_dir/build.log:" >&2
            tail -40 "$build_dir/build.log" >&2
            exit 1
        }

    log "installing musl sysroot to $SYSROOT_USR"
    rm -rf "$SYSROOT_USR"
    "${MAKE:-make}" install DESTDIR="$SYSROOT" \
        AR="$CROSS_AR" RANLIB="$CROSS_RANLIB" \
        >> "$build_dir/build.log" 2>&1

}

write_wrapper() {
    # Refresh even for a cached sysroot. The selected cross compiler, its
    # builtin headers, and the absolute location of the tree may change.
    # We use aarch64-elf-gcc (bare-metal) +
    # musl sysroot to produce a Linux-ABI static binary. The incantation
    # mirrors x86 musl-gcc: strip all default search paths, explicitly
    # link crt1.o/crti.o/libc.a/libgcc/crtn.o in the right order.
    mkdir -p "$(dirname "$CC_WRAPPER")"
    local libgcc builtin
    libgcc="$("$CROSS_CC" -print-libgcc-file-name)"
    builtin="$("$CROSS_CC" -print-file-name=include)"
    test -f "$builtin/stdatomic.h" || { echo "Missing GCC builtin headers in $builtin" >&2; exit 1; }
    cat > "$CC_WRAPPER" << WEOF
#!/bin/bash
# aarch64-musl-gcc — wrapper over $CROSS_CC + musl sysroot at $SYSROOT_USR.
# Generated by tools/build-arm64-userland.sh.

SYSROOT="$SYSROOT_USR"
LIBGCC="$libgcc"
CROSS_CC="$CROSS_CC"

# Separate output / compile-only flags from everything else.
out_flag=""
compile_only=0
static=0
user_args=()
while [ \$# -gt 0 ]; do
    case "\$1" in
        -c)      compile_only=1; user_args+=("\$1"); shift ;;
        -o)      out_flag="\$2"; shift 2 ;;
        -static) static=1; user_args+=("\$1"); shift ;;
        *)       user_args+=("\$1"); shift ;;
    esac
done

base_flags=(
    -nostdinc -nostdlib
    -isystem "\$SYSROOT/include"
    -isystem "$builtin"
    -fno-stack-protector
    -fno-pie
    -static
)

if [ \$compile_only -eq 1 ]; then
    cmd=("\$CROSS_CC" "\${base_flags[@]}" "\${user_args[@]}")
    if [ -n "\$out_flag" ]; then cmd+=(-o "\$out_flag"); fi
    exec "\${cmd[@]}"
fi

# GCC's outlined atomics can pull in lse-init.o, which calls musl's
# __getauxval. Rescan both static archives for these mutual references.
cmd=(
    "\$CROSS_CC"
    "\${base_flags[@]}"
    -Wl,--build-id=none
    "\$SYSROOT/lib/crt1.o" "\$SYSROOT/lib/crti.o"
    "\${user_args[@]}"
    -Wl,--start-group "\$SYSROOT/lib/libc.a" "\$LIBGCC" -Wl,--end-group
    "\$SYSROOT/lib/crtn.o"
)
if [ -n "\$out_flag" ]; then cmd+=(-o "\$out_flag"); fi
exec "\${cmd[@]}"
WEOF
    chmod +x "$CC_WRAPPER"

    log "musl sysroot ready: $SYSROOT_USR"
}

# ── Per-binary builders ──────────────────────────────────────────────────

# Explicit single-program builds for the external coreutils tree.
build_simple() {
    local name="$1"
    local src="${COREUTILS:-$REPO/../coreutils}/src/$name/main.c"
    if [ ! -f "$src" ]; then
        log "Missing $src; set COREUTILS to the coreutils source directory"
        return 1
    fi
    local out="$BLOB_OUT/$name.bin"
    log "building $name ($src → $out)"
    mkdir -p "$BLOB_OUT"
    "$CC_WRAPPER" -O2 -Wall -o "$out" "$src"
    "$CROSS_STRIP" -s "$out"
}

# libauth static library — built into build/musl-arm64/lib/libauth.a so
# that login can link against it. libauth itself only needs musl.
build_libauth() {
    local lib_src="$REPO/user/lib/libauth/auth.c"
    local lib_hdr="$REPO/user/lib/libauth/auth.h"
    local out_dir="$SYSROOT_USR/lib"
    local out_lib="$out_dir/libauth.a"
    log "building libauth.a"
    local tmp_obj="$REPO/build/musl-arm64-obj/auth.o"
    mkdir -p "$(dirname "$tmp_obj")"
    "$CC_WRAPPER" -c -O2 -I"$(dirname "$lib_hdr")" -o "$tmp_obj" "$lib_src"
    "$CROSS_AR" rcs "$out_lib" "$tmp_obj"
    # also copy header so -I$(sysroot)/usr/include/libauth works if we ever need it
    mkdir -p "$SYSROOT_USR/include"
    cp "$lib_hdr" "$SYSROOT_USR/include/auth.h"
}

build_login() {
    local src="$REPO/user/bin/login/main.c"
    local out="$BLOB_OUT/login.bin"
    log "building login ($src → $out)"
    build_libauth
    mkdir -p "$BLOB_OUT"
    # libauth.a is parked in $SYSROOT_USR/lib/libauth.a — pass the
    # archive path directly rather than relying on -L/-l search paths,
    # which the bare-metal cross ld doesn't find without --sysroot.
    "$CC_WRAPPER" -O2 -Wall -I"$SYSROOT_USR/include" \
        -o "$out" "$src" "$SYSROOT_USR/lib/libauth.a"
    "$CROSS_STRIP" -s "$out"
}

# stsh is a multi-file shell in user/bin/stsh/*.c.
build_stsh() {
    local srcdir="$REPO/user/bin/stsh"
    local out="$BLOB_OUT/shell.bin"
    log "building stsh (→ $out as blob name 'shell')"
    mkdir -p "$BLOB_OUT"
    local srcs=()
    for f in main.c editor.c history.c complete.c lexer.c run.c exec.c caps.c env.c; do
        srcs+=("$srcdir/$f")
    done
    "$CC_WRAPPER" -O2 -Wall -I"$srcdir" -o "$out" "${srcs[@]}"
    "$CROSS_STRIP" -s "$out"
}

# vigil: initrd/vfs-heavy init process.
build_vigil() {
    local src="$REPO/user/bin/vigil/main.c"
    local out="$BLOB_OUT/vigil.bin"
    log "building vigil ($src → $out)"
    mkdir -p "$BLOB_OUT"
    "$CC_WRAPPER" -O2 -Wall -o "$out" "$src"
    "$CROSS_STRIP" -s "$out"
    # The kernel also looks for an "init" blob which resolves to vigil.
    cp "$out" "$BLOB_OUT/init.bin"
}

# ── dispatch ─────────────────────────────────────────────────────────────

want="${1:-all}"
check_toolchain
build_musl_sysroot
write_wrapper
mkdir -p "$BLOB_OUT"

case "$want" in
    sysroot) exit 0 ;;
    all)
        build_vigil
        build_stsh
        build_login
        ;;
    vigil)  build_vigil ;;
    init)   build_vigil ;;     # init blob = vigil
    shell)  build_stsh ;;
    login)  build_login ;;
    echo|cat|ls)
        build_simple "$want" ;;
    *)
        echo "unknown blob: $want" >&2
        exit 1
        ;;
esac

log "done. blobs in $BLOB_OUT:"
ls -l "$BLOB_OUT"
