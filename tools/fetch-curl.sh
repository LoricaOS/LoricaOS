#!/bin/bash
# tools/fetch-curl.sh — fetch the curl source tarball into references/curl/.
# curl is built statically against BearSSL by tools/build-curl.sh and shipped
# as /bin/curl (used by herald's online repository client). Release tarballs
# ship a pre-generated ./configure, so no autotools regen is needed.
set -e
REPO="${REPO:-$(cd "$(dirname "$0")/.." && pwd)}"
VER="${CURL_VERSION:-8.5.0}"
URL="https://curl.se/download/curl-${VER}.tar.gz"

if [ -f "$REPO/references/curl/configure" ]; then
    echo "[curl] source already present at references/curl/ — skip"
    exit 0
fi

TMP=$(mktemp)
trap 'rm -f "$TMP"' EXIT
curl -fLsS --retry 3 -o "$TMP" "$URL"
if [[ $VER == 8.5.0 ]]; then
    echo "05fc17ff25b793a437a0906e0484b82172a9f4de02be5ed447e0cab8c3475add  $TMP" | sha256sum -c -
fi
mkdir -p "$REPO/references"
cd "$REPO/references"
tar xzf "$TMP"
rm -rf curl
mv "curl-${VER}" curl
echo "[curl] source extracted to references/curl/ (${VER})"
