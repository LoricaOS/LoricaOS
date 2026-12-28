#!/bin/bash
# Build the ARM64 packages directly. An ISO build omits the repository-only apps.
set -euo pipefail
exec bash "$(dirname "$0")/build-hpkgs.sh" arm64
