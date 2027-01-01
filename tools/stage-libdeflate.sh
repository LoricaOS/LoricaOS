#!/usr/bin/env bash
# Pinned source for Glyph's optional PNG decoder. Compile its C objects
# with the same musl compiler as the SDK, entirely in the disposable tree.
set -euo pipefail
cd "$(dirname "$0")"/..
dest=$1
archive=vendor/libdeflate-1.23.tar.gz
sha=1ab18349b9fb0ce8a0ca4116bded725be7dcbfa709e19f6f983d99df1fb8b25f
mkdir -p vendor "$dest"
if [[ ! -f $archive ]]; then
    curl -fLsS https://codeload.github.com/ebiggers/libdeflate/tar.gz/refs/tags/v1.23 \
        -o "$dest/src.tar.gz"
    echo "$sha  $dest/src.tar.gz" | sha256sum -c -
    mv "$dest/src.tar.gz" "$archive"
fi
echo "$sha  $archive" | sha256sum -c -
tar -xzf "$archive" -C "$dest" --strip-components=1
# The toolkit is statically linked. Carry the MIT notice in the same
# object as the PNG reader in the SDK and every application that uses it.
python3 - "$dest" <<'PY'
import json
from pathlib import Path
import sys
root = Path(sys.argv[1])
notice = "libdeflate 1.23\n" + (root / "COPYING").read_text()
(root / "libdeflate-notice.h").write_text(
    "static const char libdeflate_notice[] __attribute__((used)) = "
    + json.dumps(notice) + ";\n")
PY
