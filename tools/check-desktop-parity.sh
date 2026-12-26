#!/usr/bin/env bash
# Without packages, validate the plans and their shared dependency limit.
# With archive directories, check real output against the mirrored sources.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
if [[ $# == 0 ]]; then
    desktop=$(python3 "$here/desktop_packages.py" list)
    catalog=$(python3 "$here/desktop_packages.py" list --extras)
    echo "Desktop: $(wc -w <<<"$desktop") required; catalog: $(wc -w <<<"$catalog") components (plan only)"
    exit 0
fi
if [[ $# != 2 ]]; then
    echo 'usage: check-desktop-parity.sh [X86_CATALOG_DIR ARM64_CATALOG_DIR]' >&2
    exit 2
fi
python3 "$here/desktop_packages.py" parity "$1" "$2" --sources "${COMPONENT_ROOT:-/root}"
