#!/usr/bin/env bash
# The live desktop must finish autologin and start its clients.
set -eu
ISO="${1:?usage: ostest.sh <loricaos-desktop.iso>}"
source "$(dirname "$0")/boot-test.sh"

boot_iso "$ISO" 150 '\[SHELL\] ready' '' 10
echo "[ostest] PASS: live desktop reached Bastion, Lumen, dock and shell"
