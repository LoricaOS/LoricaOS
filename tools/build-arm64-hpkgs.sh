#!/usr/bin/env bash
# Build directly against the ARM64 sysroot; no previous desktop build needed.
set -eu
exec bash "$(dirname "$0")/build-desktop-packages.sh" arm64 catalog "$@"
