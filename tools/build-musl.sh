#!/bin/bash
# build-musl.sh — Build musl as a shared library for dynamic linking.
#
# Output:
#   build/musl-dynamic/usr/lib/libc.so            — shared library + interpreter
#   build/musl-dynamic/lib/ld-musl-x86_64.so.1    — symlink to libc.so
#   build/musl-dynamic/usr/bin/musl-gcc            — gcc wrapper for dynamic linking
#   build/musl-dynamic/usr/lib/musl-gcc.specs      — gcc specs file
#
# Must run on Linux (musl builds for the host architecture).

set -euo pipefail

DESTDIR="$(pwd)/build/musl-dynamic"
PATCH_HELPER="tools/patch-musl-aegis.py"
RECIPE_ID="$(python3 "$PATCH_HELPER" --recipe "$0" "$DESTDIR")"
STAMP="${DESTDIR}/.aegis-recipe"

# Alpine GCC links this runtime even for static executables. The wrapper
# searches the private sysroot, so stage just that archive when GCC has it.
SSP="$("${REALGCC:-gcc}" -print-file-name=libssp_nonshared.a)"

# Skip only a successful build of this exact recipe AND correct architecture.
if [ -f "${DESTDIR}/usr/lib/libc.so" ]; then
    if file -b "${DESTDIR}/usr/lib/libc.so" | grep -q "x86-64" &&
       [ -x "${DESTDIR}/usr/bin/musl-gcc" ] &&
       [ -s "${DESTDIR}/usr/lib/musl-gcc.specs" ] &&
       { [ ! -f "$SSP" ] || cmp -s "$SSP" "${DESTDIR}/usr/lib/libssp_nonshared.a"; } &&
       [ -f "$STAMP" ] && [ "$(cat "$STAMP")" = "$RECIPE_ID" ]; then
        echo "[build-musl] libc.so already exists (x86-64, matching Aegis recipe), skipping."
        exit 0
    fi
    echo "[build-musl] Architecture or Aegis recipe changed — rebuilding!"
fi

MUSL_SRC="$(python3 "$PATCH_HELPER" --prepare x86_64)"
# Keep the old installation if source verification fails, but remove it before
# installing so stale libraries cannot survive. No stamp until every step passes.
rm -rf "${DESTDIR}"

# Configure the fresh, patched source.
cd "${MUSL_SRC}"
echo "[build-musl] Configuring..."
# -march=x86-64: pin the baseline x86-64 ISA (SSE2 only). Without it the
# build inherits the host gcc's default -march, so building on a modern box
# (e.g. a Zen4 workstation with -march=native) bakes AVX/AVX-512 into libc —
# binaries that then #UD on any older or emulated target, notably the
# microVM's baseline CPU. Pinning here makes the userland portable
# regardless of build host. Raise to x86-64-v2/v3 only if every target CPU
# (including the microVM's) is guaranteed to support it.
# A musl host skips the wrapper by default. We always use its GCC specs.
./configure \
    --enable-wrapper=gcc \
    --prefix=/usr \
    --syslibdir=/lib \
    --enable-shared \
    CFLAGS="-O2 -fno-pie -march=x86-64"

# Build
echo "[build-musl] Building..."
make -j"$(nproc)"

# Install to DESTDIR
echo "[build-musl] Installing to ${DESTDIR}..."
make install DESTDIR="${DESTDIR}"
if [ -f "$SSP" ]; then
    cp "$SSP" "${DESTDIR}/usr/lib/libssp_nonshared.a"
fi

# Fix up paths: specs file and wrapper reference /usr/{lib,include} but we
# installed to $DESTDIR/usr/{lib,include}. Patch them to use absolute DESTDIR paths.
echo "[build-musl] Fixing up specs and wrapper paths..."
SPECS="${DESTDIR}/usr/lib/musl-gcc.specs"
# Idempotent: only rewrite the pristine /usr paths once. Re-running the sed on an
# already-patched specs doubles the DESTDIR prefix (…/musl-dynamic/…/musl-dynamic/
# usr/include) and breaks the header search path, so guard on the patched path.
if ! grep -q "${DESTDIR}/usr/lib" "$SPECS"; then
    sed -i "s|/usr/lib|${DESTDIR}/usr/lib|g; s|/usr/include|${DESTDIR}/usr/include|g" "$SPECS"
fi
# Also fix the dynamic linker path in specs to point to DESTDIR for HOST linking
# (the -dynamic-linker /lib/ld-musl-x86_64.so.1 stays as /lib/ — that's the RUNTIME path
# inside the guest kernel, not the host path)

# Fix the wrapper to point to our specs file
WRAPPER="${DESTDIR}/usr/bin/musl-gcc"
# -march=x86-64 pins the baseline ISA for everything compiled through the
# wrapper too (not just libc), so user binaries stay portable on any build host.
# It precedes "$@", so an explicit -march on a caller's command line still wins.
cat > "$WRAPPER" << WEOF
#!/bin/sh
exec "\${REALGCC:-gcc}" -march=x86-64 "\$@" -specs "${SPECS}"
WEOF
chmod +x "$WRAPPER"

printf '%s\n' "$RECIPE_ID" > "$STAMP"
echo "[build-musl] Done. libc.so at ${DESTDIR}/usr/lib/libc.so"
