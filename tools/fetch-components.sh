#!/usr/bin/env bash
# Release: fetch the locked packages, verify and assemble build/desktop-overlay.
# --candidate DIR: substitute local <id>.hpkg files in build/desktop-candidate
# only. Both modes emit the adjacent .db and Herald's per-package file lists.
set -eu
cd "$(dirname "$0")/.."

# Also used by relock-components.sh. Never re-pin as a side effect of a build.
compute_fingerprint() {
    python3 tools/desktop_packages.py fingerprint "$1"
}
[ "${COMPONENTS_LIB:-}" = 1 ] && return 0
exec python3 tools/desktop_packages.py fetch "$@"
