#!/usr/bin/env bash
# Stage the OS fonts after unpacking Lumen. Released apps statically link
# Glyph and still open the old paths. Keep regular files at those paths
# until the apps move to the Lorica names (Herald expects regular files).
set -eu
assets="$(cd "$(dirname "$0")/../assets" && pwd)"
dest="${1:?usage: stage-desktop-fonts.sh <font-directory>}"
mkdir -p "$dest"
install -m 0644 "$assets/LoricaSans-Regular.ttf" "$dest/LoricaSans-Regular.ttf"
install -m 0644 "$assets/LoricaMono-Regular.ttf" "$dest/LoricaMono-Regular.ttf"
install -m 0644 "$assets/LoricaSans-Regular.ttf" "$dest/Inter-Regular.ttf"
install -m 0644 "$assets/LoricaMono-Regular.ttf" "$dest/JetBrainsMono-Regular.ttf"
