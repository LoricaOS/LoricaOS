#!/usr/bin/env bash
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
printf kernel > "$TMP/kernel"
printf rootfs > "$TMP/rootfs"
kh="$(tools/blake2b.sh "$TMP/kernel")"
rh="$(tools/blake2b.sh "$TMP/rootfs")"
KERNEL_HASH="$kh" ROOTFS_HASH="$rh" ESP_HASH="$rh" \
    tools/gen-limine-conf.sh test > "$TMP/limine.conf"
grep -q "aegis.elf#$kh" "$TMP/limine.conf"
[ "$(grep -c "rootfs.img#$rh" "$TMP/limine.conf")" = 1 ]
grep -q '^editor_enabled: no$' "$TMP/limine.conf"
grep -q '^hash_mismatch_panic: yes$' "$TMP/limine.conf"
for mode in live dev installed server server-installed; do
    SOAK_SECONDS=3600 tools/gen-limine-conf.sh "$mode" > "$TMP/$mode.conf"
    if grep -Eq 'lumen_menu_test|proc_trace|resolution:|stresssoak|soak_seconds' "$TMP/$mode.conf"; then
        echo "unexpected desktop diagnostic on $mode" >&2
        exit 1
    fi
    case "$mode" in
        installed|live) timeout=0.25 ;;
        server-installed) timeout=3 ;;
        *) timeout=0 ;;
    esac
    [ "$(sed -n 's/^timeout: //p' "$TMP/$mode.conf")" = "$timeout" ]
    if [ "$mode" = installed ] || [ "$mode" = live ]; then
        # The short window must be hidden by Limine itself. Kernel quiet
        # takes effect too late. Only the default entry gets the splash.
        [ "$(sed -n 's/^quiet: //p' "$TMP/$mode.conf")" = yes ]
        [ "$(grep -c 'splash=' "$TMP/$mode.conf")" = 1 ]
        live_arg=""
        if [ "$mode" = live ]; then live_arg=" aegis_live=1"; fi
        awk -v live="$live_arg" -v RS='' -F '\n' '
            function entry(title, args) {
                return $1 == "/LoricaOS (" title ")" && $NF == "    cmdline: " args live
            }
            NR == 2 && entry("graphical", "boot=graphical quiet splash=sunrise") { graphical = 1 }
            entry("text", "boot=text quiet") { text = 1 }
            entry("debug", "boot=text") { debug = 1 }
            entry("input diagnostics", "boot=graphical greeter_diag") { diagnostics = 1 }
            END { exit !(graphical && text && debug && diagnostics) }
        ' "$TMP/$mode.conf"
    elif grep -Eq '^quiet:|splash=' "$TMP/$mode.conf"; then
        echo "unexpected desktop splash on $mode" >&2
        exit 1
    fi
done
unset SOAK_SECONDS
# Supplying a fourth module changes only that line in each live entry.
WITH_FW=1 FW_HASH="$rh" tools/gen-limine-conf.sh live > "$TMP/wifi.conf"
WITH_FW=1 FW_HASH="$rh" WITH_NVIDIA_FW=1 NVIDIA_FW_HASH="$kh" \
    tools/gen-limine-conf.sh live > "$TMP/nvidia.conf"
awk -v wifi="boot():/boot/iwlwifi.ucode#$rh" -v nv="boot():/boot/nvidia.fw#$kh" '
    $1 == "module_path:" {
        ++slot
        if ((slot == 3 && $2 != wifi) || (slot == 4 && $2 != nv)) exit 1
    }
    $1 == "cmdline:" { if (slot != 4) exit 1; slot = 0; entries++ }
    END { if (entries != 4) exit 1 }
' "$TMP/nvidia.conf"
grep -v '/nvidia\.fw#' "$TMP/nvidia.conf" | cmp - "$TMP/wifi.conf"
# Only the explicit GPU test carries the firmware, in the same slot as live.
WITH_FW=1 FW_HASH="$rh" tools/gen-limine-conf.sh transformer > "$TMP/story.conf"
WITH_FW=1 FW_HASH="$rh" WITH_NVIDIA_FW=1 NVIDIA_FW_HASH="$kh" \
    tools/gen-limine-conf.sh transformer-nvidia > "$TMP/story-gpu.conf"
sed '1s/transformer-nvidia/transformer/; /nvidia\.fw#/d' "$TMP/story-gpu.conf" | cmp - "$TMP/story.conf"
awk -v nv="boot():/boot/nvidia.fw#$kh" '
    $1 == "module_path:" { ++slot; if (slot == 4 && $2 != nv) exit 1 }
    END { if (slot != 4) exit 1 }
' "$TMP/story-gpu.conf"
grep -q '^    cmdline: boot=text quiet storytest aegis_live=1$' "$TMP/story-gpu.conf"
if tools/gen-limine-conf.sh transformer-nvidia >/dev/null 2>&1; then exit 1; fi
if WITH_FW=1 FW_HASH="$rh" WITH_NVIDIA_FW=1 NVIDIA_FW_HASH="$kh" \
    tools/gen-limine-conf.sh transformer >/dev/null 2>&1; then exit 1; fi
if WITH_FW=0 WITH_NVIDIA_FW=1 NVIDIA_FW_HASH="$kh" \
    tools/gen-limine-conf.sh live >/dev/null 2>&1; then exit 1; fi
if WITH_FW=1 FW_HASH="$rh" WITH_NVIDIA_FW=1 NVIDIA_FW_HASH= \
    tools/gen-limine-conf.sh live >/dev/null 2>&1; then exit 1; fi
if WITH_FW=1 FW_HASH="$rh" WITH_NVIDIA_FW=1 NVIDIA_FW_HASH="$kh" \
    tools/gen-limine-conf.sh installed >/dev/null 2>&1; then exit 1; fi
awk -v RS='' '
    index($0, "/LoricaOS (previous kernel)") == 1 && index($0, "path: boot():/boot/aegis.old") && /cmdline: boot=text$/ { previous = 1 }
    /^\/LoricaOS Recovery / && index($0, "path: boot():/boot/aegis.old") && index($0, "module_path: boot():/boot/recovery.img") && /cmdline: recovery$/ { recovery = 1 }
    END { exit !(previous && recovery) }
' "$TMP/installed.conf"
tools/gen-limine-conf.sh soak > "$TMP/soak.conf"
grep -q ' stresssoak soak_seconds=600 aegis_live=1$' "$TMP/soak.conf"
SOAK_SECONDS=3600 tools/gen-limine-conf.sh soak > "$TMP/hour.conf"
grep -q ' stresssoak soak_seconds=3600 aegis_live=1$' "$TMP/hour.conf"
for seconds in '' 10 122 0900 999999 3600x '600 extra'; do
    if SOAK_SECONDS="$seconds" tools/gen-limine-conf.sh soak >/dev/null 2>&1; then exit 1; fi
done
for size in 800x600 1600x900 1920x1080 1920x1200 2560x1440; do
    tools/gen-limine-conf.sh live "$size" > "$TMP/display.conf"
    grep -q "^    resolution: ${size}x32$" "$TMP/display.conf"
done
if tools/gen-limine-conf.sh installed 800x600 >/dev/null 2>&1; then exit 1; fi
if tools/gen-limine-conf.sh live unsupported >/dev/null 2>&1; then exit 1; fi
tools/gen-limine-conf.sh desktop-probe > "$TMP/desktop-probe.conf"
grep -q 'cmdline: boot=graphical quiet lumen_menu_test=1 aegis_live=1' "$TMP/desktop-probe.conf"
tools/gen-limine-conf.sh session-probe > "$TMP/session-probe.conf"
grep -qx '    cmdline: boot=graphical quiet proc_trace aegis_live=1' "$TMP/session-probe.conf"
echo "boot-integrity: PASS (kernel/module hashes, fail-closed policy and boot menu)"
