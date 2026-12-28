#!/bin/sh
set -eu

out=${1:-vendor/iwlwifi-cc-a0-59.ucode}
primary='https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/iwlwifi-cc-a0-59.ucode?h=20210315'
fallback='https://gitlab.com/kernel-firmware/linux-firmware/-/raw/20210315/iwlwifi-cc-a0-59.ucode'
want='e18cbc975bdde4f5bc14796f23ca19e712f05b4c365c4be0a19f1a2b3b768af8'
mkdir -p "$(dirname "$out")"
tmp=$(mktemp "${out}.tmp.XXXXXX")
trap 'rm -f -- "$tmp"' EXIT
trap 'exit 1' HUP INT TERM

for url in "$primary" "$fallback"; do
    curl -fL "$url" -o "$tmp" || continue
    got=$(sha256sum < "$tmp")
    if [ "${got%% *}" != "$want" ]; then
        echo "iwlwifi firmware checksum mismatch from $url" >&2
        continue
    fi
    chmod 644 "$tmp"
    mv "$tmp" "$out"
    exit 0
done

echo "Failed to fetch verified iwlwifi firmware from either source" >&2
exit 1
