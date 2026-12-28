#!/bin/bash
# Build the desktop packages and system release from the local x86 mirrors.
set -euo pipefail
exec bash "$(dirname "$0")/build-hpkgs.sh" x86_64
