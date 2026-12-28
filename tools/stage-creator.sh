#!/usr/bin/env bash
# Populate a private desktop overlay with the native tools for the v2 preview.
set -euo pipefail
: "${SDK:?unpacked Glyph v2 SDK}" "${SYSROOT:?target musl usr directory}" "${DEPS:?build-creator-deps output}"
: "${CC:?target compiler}" "${STRIP:?target strip}"
out=${1:?usage: stage-creator.sh <fresh desktop overlay>}
arc=$DEPS/libarchive-3.8.5
tcc=$DEPS/tinycc-a338258
gnu=$DEPS/make-4.4
test -s "$SDK/lib/libglyph.a" && test -s "$SYSROOT/lib/libc.a" || exit 1
mkdir -p "$out"/{apps/developer,bin,etc/aegis/caps.d,usr/include/glyph,usr/local/lib/tcc/include,usr/lib,usr/share/developer,usr/share/licenses/creator}
flags=(-O2 -std=gnu11 -fno-pie -no-pie -Wall -Wextra -I"$SDK/include")
"$CC" "${flags[@]}" -I"$arc/libarchive" -Wl,--gc-sections user/bin/archive/{main,pack}.c \
    "$SDK/lib/libglyph.a" "$arc/.libs/libarchive.a" "$DEPS/zstatic/libz.a" -lm -o "$out/bin/archive"
"$CC" "${flags[@]}" user/bin/developer/main.c "$SDK/lib/libglyph.a" -lm -o "$out/bin/developer"
"$STRIP" "$out/bin/archive" "$out/bin/developer"
"$STRIP" -o "$out/bin/tcc" "$tcc/tcc"
"$STRIP" -o "$out/bin/make" "$gnu/make"
cp "$out/bin/developer" "$out/apps/developer/developer"
printf 'name=New Project\nexec=developer\n' > "$out/apps/developer/app.ini"
printf 'service\n' > "$out/etc/aegis/caps.d/developer"
printf 'service VOLUME\n' > "$out/etc/aegis/caps.d/archive"
cp -R "$SYSROOT/include/." "$out/usr/include/"
cp -R "$SDK/include/." "$out/usr/include/glyph/"
cp "$SYSROOT"/lib/*.{a,o} "$SDK/lib/libglyph.a" "$tcc/libtcc1.a" "$out/usr/lib/"
cp "$tcc"/include/*.h "$out/usr/local/lib/tcc/include/"
cp -R user/bin/developer/templates/. "$out/usr/share/developer/"
licenses=$out/usr/share/licenses/creator
cp "$arc/COPYING" "$licenses/libarchive"
cp "$gnu/COPYING" "$licenses/make"
cp "$tcc/COPYING" "$licenses/tcc"
cp build/installer-zlib/LICENSE "$licenses/zlib"
echo "Staged native compiler, two templates, Make, Glyph SDK, development and archive tools"
