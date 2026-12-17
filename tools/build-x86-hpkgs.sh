#!/usr/bin/env bash
# Desktop, catalog extras and the x86-only system release.
set -eu
exec bash "$(dirname "$0")/build-desktop-packages.sh" x86_64 catalog "$@"
