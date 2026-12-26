#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
# Explicit allowlist: do not publish Git metadata, remote source or test files.
mkdir -p _site/try/runtime
cp style.css nav.js community.css community.js CNAME _site/
touch _site/.nojekyll
cp -R assets _site/
cp try/*.js try/*.css _site/try/
python3 tools/assemble-pages.py

check() {
    printf '%s  %s\n' "$1" "$2" | shasum -a 256 -c --status
}

asset() {
    local name=$1 digest=$2 url=$3 dest=${4:-"_site/try/runtime/$1"}
    if [[ -f $dest ]] && check "$digest" "$dest"; then
        return
    fi
    if [[ -n ${RUNTIME_DIR:-} ]]; then
        cp "$RUNTIME_DIR/$name" "$dest.part"
    else
        curl --fail --show-error --silent --location --retry 2 --max-time 120 "$url" -o "$dest.part"
    fi
    check "$digest" "$dest.part" || { echo "Checksum mismatch: $name" >&2; exit 1; }
    mv "$dest.part" "$dest"
}
em=https://portlandhodl.github.io/v86_64
source=https://raw.githubusercontent.com/portlandhodl/v86_64/c394574477b57eadfc859f593b4aecb08fa37cb6
# Upstream's combined build also auto-starts its standalone machine manager.
# It expects a different page, modifies storage and throws on a missing button.
# Stage only the library prefix for this exact bundle. Verify both sides of the cut.
library=_site/try/runtime/v86.js
library_hash=bf49f4dc2e3c375ddc14cc61a075f3061e4f302f0bc0cc35e2446ebafca23877
if [[ ! -f $library ]] || ! check "$library_hash" "$library"; then
    bundle=$(mktemp)
    trap 'rm -f "$bundle" "$bundle.part"' EXIT
    asset v86_all.js d84c4279325bc3f4084dad32f985bce60809ae7c49f780d81e63ac96f7e8947c "$em/build/v86_all.js" "$bundle"
    python3 - "$bundle" "$library.part" <<'PY'
from pathlib import Path
import sys

boundary = b'const bj="memory_size video_memory_size networking_proxy disable_audio enable_acpi boot_order"'
library, _ = Path(sys.argv[1]).read_bytes().split(boundary)
Path(sys.argv[2]).write_bytes(library + b"\n")
PY
    check "$library_hash" "$library.part" || { echo "Unexpected emulator library" >&2; exit 1; }
    mv "$library.part" "$library"
fi
asset v86.wasm fc9e655c68eaf8aed50ccf987897bfb211ae793832b498a6d9c6a4733618ad2b "$em/build/v86.wasm"
asset seabios.bin 73e3f359102e3a9982c35fce98eb7cd08f18303ac7f1ba6ebfbe6cdc1c244d98 "$source/bios/seabios.bin"
asset vgabios.bin a4bc0d80cc3ca028c73dafa8fee396b8d054ce87ebd8abfbd31b06b437607880 "$source/bios/vgabios.bin"
asset desktop-2.0.0-alpha.1.iso 413accfe047aa3c9d386b8da9f120a3e427284d751235abe50bc05159f49cabc https://github.com/LoricaOS/LoricaOS/releases/download/v2.0.0-alpha.1/loricaos-desktop-2.0.0-alpha.1.iso
asset desktop.iso 01536bf20e73adba890ab9aa810f4180a7e6da21aef29a923a2cf046bc9dd33e https://github.com/LoricaOS/LoricaOS/releases/download/v1.6.2/loricaos-desktop-1.6.2.iso
cp try/V86-LICENSE.txt try/SEABIOS-LICENSE.txt _site/try/
