#!/bin/bash
# tools/build-curl.sh — configure and compile curl with BearSSL.
# Cross-parametrizable: set CC/HOST/BEARSSL_INSTALL/STRIP/SUFFIX to build for
# another arch (arm64: CC=<aarch64 musl gcc> HOST=aarch64-linux-musl
# BEARSSL_INSTALL=.../bearssl-install-arm64 STRIP=aarch64-linux-gnu-strip
# SUFFIX=-arm64 → build/curl-arm64/curl). herald forks /bin/curl for network.
set -euo pipefail

REPO="${REPO:-$(cd "$(dirname "$0")/.." && pwd)}"
CC="${CC:-musl-gcc}"
HOST="${HOST:-x86_64-linux-musl}"
STRIP="${STRIP:-strip}"
SUFFIX="${SUFFIX:-}"
BEARSSL_INSTALL="${BEARSSL_INSTALL:-$REPO/build/bearssl-install}"
CURL_SRC="$REPO/references/curl"
BUILD_DIR="$REPO/build/curl-build${SUFFIX}"
OUT="$REPO/build/curl${SUFFIX}"

# Fetch the curl source if it isn't vendored yet.
[ -f "$CURL_SRC/configure" ] || bash "$REPO/tools/fetch-curl.sh"

mkdir -p "$BUILD_DIR" "$OUT"

cd "$BUILD_DIR"

# Aegis puts argv strings on the writable user stack. Without a binfmt
# handler, curl's configure cannot run its ARM64 probe and defaults to
# leaving sensitive arguments visible. Require the same scrubbing either
# way. Keep the probe and fail on a negative result below.
if [[ $HOST == aarch64-linux-musl ]]; then
    export CPPFLAGS="${CPPFLAGS:-} -DHAVE_WRITABLE_ARGV=1"
fi

"$CURL_SRC/configure" \
  CC="$CC" \
  CFLAGS="-O2 -fno-pie" \
  LDFLAGS="-static -no-pie -L$BEARSSL_INSTALL/lib -L$BEARSSL_INSTALL/lib64" \
  PKG_CONFIG="" \
  --srcdir="$CURL_SRC" \
  --prefix="$OUT/install" \
  --host=$HOST \
  --disable-shared \
  --enable-static \
  --without-openssl \
  --without-mbedtls \
  --without-wolfssl \
  --without-libpsl \
  --without-libidn2 \
  --without-nghttp2 \
  --without-nghttp3 \
  --without-zlib \
  --without-brotli \
  --without-zstd \
  --disable-ldap \
  --disable-ldaps \
  --disable-rtsp \
  --disable-pop3 \
  --disable-imap \
  --disable-smtp \
  --disable-telnet \
  --disable-dict \
  --disable-tftp \
  --disable-gopher \
  --disable-mqtt \
  --disable-threaded-resolver \
  --with-bearssl="$BEARSSL_INSTALL" \
  --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt

if [[ $HOST == aarch64-linux-musl ]] && ! grep -Eq '^curl_cv_writable_argv=(yes|cross)$' config.log; then
    echo "[curl] ARM64 requires writable argv for argument scrubbing" >&2
    exit 1
fi

# Do NOT force a -static tool link: curl's tool shares curlx_* symbols with
# libcurl that don't resolve in a plain static relink against this curl/bearssl,
# and libtool emits a dynamic tool anyway. A dynamic curl is fine on Aegis — the
# musl dynamic linker (/lib/ld-musl-x86_64.so.1) and libc.so are present, and
# BearSSL is baked into the static libcurl.a, so curl only needs libc at runtime.
make -j"${JOBS:-$(nproc)}" V=1

if [ ! -f src/curl ]; then
    echo "[curl] ERROR: make did not produce src/curl" >&2
    exit 1
fi

cp src/curl "$OUT/curl"
"$STRIP" "$OUT/curl"
echo "[curl] built: $OUT/curl ($(du -sh "$OUT/curl" | cut -f1)), $(file -b "$OUT/curl" | cut -d, -f1)"
