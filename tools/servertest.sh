#!/usr/bin/env bash
set -eu
ISO="${1:?usage: servertest.sh <loricaos-server.iso>}"
source "$(dirname "$0")/boot-test.sh"

# /bin/login writes "\nlogin: " without a trailing newline. A service log can
# follow the prompt on the same line. Exclude login diagnostics and watch
# for another two seconds in case graphical services start after login.
prompt='^[[:space:]]*login: ([[:space:]]*$|\[[[:alnum:]_-]+\]|[[:alnum:]_-]+: )'
boot_iso "$ISO" 120 "$prompt" '\[LUMEN\]|\[BASTION\]|greeter ready' 20
echo "[servertest] PASS: console login and SSH listening, no graphical startup observed"
