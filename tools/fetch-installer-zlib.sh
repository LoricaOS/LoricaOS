#!/bin/sh
# Private source tree for the installer decoder, never a host or guest libz.
set -eu
cd "$(dirname "$0")/.."
version=1.4
digest=02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584
archive="references/zlib-$version.tar.gz"
mkdir -p build references
tmp=$(mktemp -d build/installer-zlib.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
if [ ! -f "$archive" ]; then
    curl -fsSL --retry 2 "https://zlib.net/zlib-$version.tar.gz" -o "$tmp/download"
    echo "$digest  $tmp/download" | sha256sum -c -
    mv "$tmp/download" "$archive"
else
    echo "$digest  $archive" | sha256sum -c -
fi
tar xzf "$archive" -C "$tmp"
rm -rf build/installer-zlib
mv "$tmp/zlib-$version" build/installer-zlib
touch build/installer-zlib/.ready
