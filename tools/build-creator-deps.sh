#!/usr/bin/env bash
# Private x86_64 creator image dependencies. Neither the release package set
# nor the compiler used by the rest of the desktop is changed.
set -euo pipefail
: "${DEPS:?output directory}" "${CC:?target musl compiler}"
: "${MAKE:=make}" "${HOSTCC:=cc}" "${JOBS:=4}"
: "${AR:=ar}" "${NM:=nm}" "${STRIP:=strip}" "${RANLIB:=ranlib}"
: "${ZLIB:=$PWD/build/installer-zlib}" "${CREATOR_CACHE:=$PWD/references/creator}"
export CC AR NM RANLIB STRIP MAKE
mkdir -p "$DEPS" "$CREATOR_CACHE"
fetch() {
    local file="$CREATOR_CACHE/$1.tar.gz" url="$2" sha="$3"
    if [[ ! -s "$file" ]]; then
        curl --fail --location --retry 3 -o "$file.part" "$url"
        echo "$sha  $file.part" | sha256sum -c -
        mv "$file.part" "$file"
    fi
    echo "$sha  $file" | sha256sum -c -
    tar -xzf "$file" -C "$DEPS"
}
fetch tinycc https://codeload.github.com/TinyCC/tinycc/tar.gz/a338258 7ce07686e08b011f54e6937fee3bd22bcc95e65da9d1d96e3f25c4db7af37428
fetch make https://ftp.gnu.org/gnu/make/make-4.4.tar.gz 581f4d4e872da74b3941c874215898a7d35802f03732bdccee1d4a7979105d18
fetch libarchive https://www.libarchive.org/downloads/libarchive-3.8.5.tar.gz 8a60f3a7bfd59c54ce82ae805a93dba65defd04148c3333b7eaa2102f03b7ffd
cd "$DEPS"
export GIT_CEILING_DIRECTORIES="$PWD"
(
    cd tinycc-a338258
    ./configure --cpu=x86_64 --targetos=Linux --config-musl --cc="$CC" --ar="$AR" \
        --extra-cflags="-O2 -static -D__linux__" --extra-ldflags=-static \
        --sysincludepaths='{B}/include:/usr/include' --libpaths=/usr/lib --crtprefix=/usr/lib
    # Only this generator runs on the build host.
    "$HOSTCC" -DC2STR conftest.c -o c2str.exe
    "$MAKE" -j"$JOBS" tcc
    "$MAKE" -C lib ../libtcc1.a XCC="$CC" XAR="$AR" XFLAGS='-D__linux__ -O2 -I..'
)
(
    cd make-4.4
    CFLAGS='-std=gnu11 -O2 -static -D__linux__' LDFLAGS=-static \
        ./configure --host=x86_64-linux-musl --disable-nls --without-guile \
        ac_cv_func_posix_spawn=no ac_cv_func_posix_spawnp=no \
        ac_cv_func_vfork=no ac_cv_func_vfork_works=no ac_cv_func_fork_works=yes
    "$MAKE" -j"$JOBS"
)
mkdir -p zstatic
(
    cd zstatic
    cp "$ZLIB"/{zlib.h,zconf.h} .
    "$CC" -O2 -c -DNO_GZCOMPRESS "$ZLIB"/{inflate,inftrees,inffast,adler32,zutil,crc32,deflate,trees}.c
    "$AR" rcs libz.a *.o
)
z=$PWD/zstatic
cd libarchive-3.8.5
CFLAGS='-Os -std=gnu11 -D__linux__ -D__unix__ -ffunction-sections -fdata-sections' \
    CPPFLAGS="-I$z" LDFLAGS="-L$z -static" ./configure --host=x86_64-linux-musl \
    --disable-shared --without-xml2 --without-expat --without-openssl --without-nettle \
    --without-lz4 --without-lzma --without-bz2lib --without-zstd --without-iconv \
    --without-libb2 --disable-acl --disable-xattr --disable-bsdtar --disable-bsdcpio \
    --disable-bsdcat --disable-bsdunzip --disable-tests
grep -q '^#define HAVE_ZLIB_H 1' config.h
"$MAKE" -j"$JOBS" libarchive.la
