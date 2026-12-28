#!/bin/sh
# gen-limine-conf.sh — single source of truth for every Aegis boot config.
#
# Emits a Limine v12.x `limine.conf` to stdout for the requested build mode.
# This one script replaces the four drifting GRUB configs (grub.cfg,
# grub-test.cfg, grub-installer-test.cfg, grub-installed.cfg). The modes differ
# only in: timeout, which kernel partition the loader reads (the boot media for
# live ISOs vs the installed ext2 root by GPT GUID), whether the rootfs/esp
# ramdisks are passed as Limine protocol modules, and the kernel cmdline.
#
# Usage: gen-limine-conf.sh <mode>
#   live            aegis.iso              graphical default; graphical/text/debug; modules
#   test            aegis-test.iso         single text entry; timeout 0; modules
#   installer-test  aegis-installer-test.iso  single graphical autologin entry; timeout 0; modules
#   desktop-probe   probe.iso             candidate menu probe; timeout 0; modules
#   session-probe   disposable desktop with process lifecycle diagnostics
#   installed       esp.img (on-disk ESP)  graphical/text/debug/recovery; NO normal-root module
#
# The kernel boots via the Limine protocol (its primary path since the boot
# rework; the multiboot2 header is kept only as a microvm/GRUB fallback). Limine
# passes the rootfs/esp as protocol modules in config order (first =
# ramdisk0/rootfs, second = ramdisk1/esp) and a 32bpp linear framebuffer via the
# framebuffer request — so there is no gfxmode to set.
set -eu

mode="${1:?usage: gen-limine-conf.sh <live|test|installer-test|installed>}"
if [ "$mode" = qwen4 ] && [ "${WITH_NVIDIA_FW:-0}" = 1 ]; then
    : "${NVIDIA_FW_HASH:?missing NVIDIA firmware digest}"
elif [ "${WITH_NVIDIA_FW:-0}" = 1 ]; then
    if { [ "$mode" != live ] && [ "$mode" != transformer-nvidia ]; } || [ "${WITH_FW:-0}" != 1 ] ||
       [ -z "${FW_HASH:-}" ] || [ -z "${NVIDIA_FW_HASH:-}" ]; then
        echo 'NVIDIA firmware requires a desktop or transformer NVIDIA image and both firmware hashes' >&2
        exit 2
    fi
elif [ "$mode" = transformer-nvidia ]; then
    echo 'Missing NVIDIA firmware for GPU test' >&2
    exit 2
fi
resolution=${2:-}
if [ -n "$resolution" ]; then
    case "$mode:$resolution" in
        live:800x600|live:1600x900|live:1920x1080|live:1920x1200|live:2560x1440) ;;
        *) echo 'Unsupported resolution override (live desktop test modes only)' >&2; exit 2 ;;
    esac
fi

# Every mode loads the kernel from the partition Limine itself booted from
# (`boot()`): the ISO9660 volume for the live ISOs, or the FAT ESP for the
# installed system. The installed system's ESP carries its own copy of
# aegis.elf (Makefile bakes it into esp.img) — Limine reads FAT reliably,
# whereas its ext2 driver chokes on our rootfs (1 KiB blocks / dir_index).
# The kernel then mounts the real ext2 root from nvme itself, so the installed
# entries need no ramdisk modules.
KPATH="boot():/boot/aegis.elf"

hashed_path() { # $1 path, $2 hash environment value
    if [ -n "$2" ]; then printf '%s#%s' "$1" "$2"; else printf '%s' "$1"; fi
}

# Live media (anything booted from the ISO) marks the cmdline with
# aegis_live=1. Userspace branches on it: vigil removes the installer
# binaries on unmarked (installed) boots; citadel-dock only shows the
# installer icon on marked (live) boots.
case "$mode" in
    installed|live)
        # Limine 12.5.2 jumps straight to autoboot at zero, even with a
        # key pending. Leave a short, silent window for Home or an arrow.
        TIMEOUT=0.25
        if [ "$mode" = live ]; then
            WITH_MODULES=1
            LIVE_ARG=" aegis_live=1"
        else
            WITH_MODULES=0
            LIVE_ARG=""
        fi
        ;;
    server)
        # Server live ISO: text console only (no compositor to boot into).
        WITH_MODULES=1
        TIMEOUT=0
        LIVE_ARG=" aegis_live=1"
        ;;
    qwen4)
        # The large weights live on the guest's ext2 disk alongside userland.
        WITH_MODULES=0
        TIMEOUT=0
        LIVE_ARG=""
        ;;
    server-installed)
        # Installed server: text console only, boots ext2 root from disk.
        WITH_MODULES=0
        TIMEOUT=3
        LIVE_ARG=""
        ;;
    dev)
        # Developer/profiling desktop ISO: graphical, NON-quiet (so vigil's
        # [UBOOT] timeline + service logs reach the serial console). Autologin
        # comes from /etc/aegis/autologin baked into the dev rootfs (AUTOLOGIN=),
        # not the cmdline. aegis_live=1 keeps it live (installers/autologin not
        # stripped). Built by `make desktop-dev-iso` — never a shipped artifact.
        WITH_MODULES=1
        TIMEOUT=0
        LIVE_ARG=" aegis_live=1"
        ;;
    test|installer-test|desktop-probe|session-probe|dltest|perfbench|selftest|compute|transformer|transformer-nvidia|infer|soak|ffsmoke|videoplay)
        WITH_MODULES=1
        TIMEOUT=0
        LIVE_ARG=" aegis_live=1"
        ;;
    *)
        echo "gen-limine-conf.sh: unknown mode '$mode'" >&2
        exit 1
        ;;
esac

emit_entry() {  # $1 = title, $2 = cmdline
    printf '/%s\n' "$1"
    printf '    protocol: limine\n'
    if [ -n "$resolution" ]; then printf '    resolution: %sx32\n' "$resolution"; fi
    printf '    path: %s\n' "$(hashed_path "$KPATH" "${KERNEL_HASH:-}")"
    if [ "$WITH_MODULES" = 1 ]; then
        printf '    module_path: %s\n' "$(hashed_path 'boot():/boot/rootfs.img' "${ROOTFS_HASH:-}")"
        printf '    module_path: %s\n' "$(hashed_path 'boot():/boot/esp.img' "${ESP_HASH:-}")"
        # 3rd module (module2) = iwlwifi firmware, when the ISO carries it. The
        # kernel reads it via arch_get_module3/ramdisk_get_fw_blob for the AX200.
        [ "${WITH_FW:-0}" = 1 ] && printf '    module_path: %s\n' \
            "$(hashed_path 'boot():/boot/iwlwifi.ucode' "${FW_HASH:-}")"
        if [ "${WITH_NVIDIA_FW:-0}" = 1 ]; then
            printf '    module_path: %s\n' "$(hashed_path 'boot():/boot/nvidia.fw' "$NVIDIA_FW_HASH")"
        fi
    elif [ "$mode" = qwen4 ] && [ "${WITH_NVIDIA_FW:-0}" = 1 ]; then
        printf '    module_path: %s\n' "$(hashed_path 'boot():/boot/nvidia.fw' "$NVIDIA_FW_HASH")"
        printf '    module_cmdline: aegis-nvidia\n'
    fi
    printf '    cmdline: %s\n\n' "$2"
}

emit_old_entry() { # installed media only; same rootfs, retained kernel slot
    printf '/LoricaOS (previous kernel)\n'
    printf '    protocol: limine\n'
    printf '    path: %s\n' "$(hashed_path 'boot():/boot/aegis.old' "${OLD_KERNEL_HASH:-${KERNEL_HASH:-}}")"
    printf '    cmdline: boot=text\n\n'
}

emit_recovery_entry() {
    printf '/LoricaOS Recovery (previous kernel)\n'
    printf '    protocol: limine\n'
    printf '    path: %s\n' "$(hashed_path 'boot():/boot/aegis.old' "${OLD_KERNEL_HASH:-${KERNEL_HASH:-}}")"
    printf '    module_path: %s\n' "$(hashed_path 'boot():/boot/recovery.img' "${RECOVERY_HASH:-}")"
    printf '    cmdline: recovery\n\n'
}

printf '# Generated by tools/gen-limine-conf.sh (mode: %s) — do not edit by hand.\n' "$mode"
printf 'timeout: %s\n' "$TIMEOUT"
if [ "$mode" = live ] || [ "$mode" = installed ]; then
    # Loader quiet is separate from Aegis quiet. Keep Limine's own heading
    # (including its firmware status) when the menu is opened.
    printf 'quiet: yes\n'
    printf 'term_background: 00101732\n'
    printf 'term_foreground: e1e4ff\n'
    printf 'interface_branding_colour: ffdbb4\n'
    printf 'interface_help_colour: 97f1de\n'
fi
printf 'editor_enabled: no\n'
printf 'hash_mismatch_panic: yes\n'
printf 'measured_boot: yes\n\n'

case "$mode" in
    live|installed)
        emit_entry "LoricaOS (graphical)" "boot=graphical quiet splash=sunrise$LIVE_ARG"
        emit_entry "LoricaOS (text)"      "boot=text quiet$LIVE_ARG"
        emit_entry "LoricaOS (debug)"     "boot=text$LIVE_ARG"
        # Graphical boot with the greeter input-diagnostics line enabled
        # (greeter_diag). Off by default so production greeters are clean;
        # selectable here for serial-less "is the keyboard alive?" triage.
        emit_entry "LoricaOS (input diagnostics)" "boot=graphical greeter_diag$LIVE_ARG"
        if [ "$mode" = installed ]; then
            emit_old_entry
            emit_recovery_entry
        fi
        ;;
    test)
        emit_entry "LoricaOS (test)" "boot=text quiet$LIVE_ARG"
        ;;
    session-probe)
        # Diskless recovery fixture only. No installer template or normal
        # boot entry should carry this opt-in process log.
        emit_entry "LoricaOS (session probe)" "boot=graphical quiet proc_trace$LIVE_ARG"
        ;;
    dev)
        # NON-quiet so vigil's [UBOOT] timeline + service logs hit the serial
        # console for boot profiling. Autologin comes from /etc/aegis/autologin
        # in the dev rootfs (no bastion_autologin= cmdline, no test password).
        emit_entry "LoricaOS (dev)" "boot=graphical$LIVE_ARG"
        ;;
    soak)
        # Graphical stability soak: production graphical config, passwordless
        # autologin (so the compositor actually starts, unattended), and the
        # `stresssoak` token that starts the stresstest vigil service.
        seconds=${SOAK_SECONDS-600}
        case "$seconds" in
            ''|0*|*[!0-9]*|??????*) echo 'invalid SOAK_SECONDS' >&2; exit 2 ;;
        esac
        if [ "$seconds" -lt 120 ] || [ "$seconds" -gt 86400 ] || [ $((seconds % 10)) -ne 0 ]; then
            echo 'expected SOAK_SECONDS=120..86400 in steps of 10' >&2
            exit 2
        fi
        emit_entry "LoricaOS (soak)" \
            "boot=graphical quiet bastion_autologin=live stresssoak soak_seconds=$seconds$LIVE_ARG"
        ;;
    videoplay)
        # Autoplay a test clip with lumen-video: graphical autologin + the
        # `videoplay` token that fires the autoplay service (tools/video-iso.sh).
        emit_entry "LoricaOS (video)" \
            "boot=graphical quiet bastion_autologin=live videoplay$LIVE_ARG"
        ;;
    installer-test)
        emit_entry "LoricaOS (installer-test)" "boot=graphical quiet bastion_autologin=root$LIVE_ARG"
        ;;
    desktop-probe)
        # Only the diagnostic image starts the interactive menu probe. Use
        # the same live session as the normal desktop; no login override.
        emit_entry "LoricaOS (menu test)" "boot=graphical quiet lumen_menu_test=1$LIVE_ARG"
        ;;
    dltest)
        emit_entry "LoricaOS (dltest)" "boot=text quiet dltest$LIVE_ARG"
        ;;
    perfbench)
        emit_entry "LoricaOS (perfbench)" "boot=text quiet perfbench_ipc perfbench_fs$LIVE_ARG"
        ;;
    transformer|transformer-nvidia)
        emit_entry "LoricaOS (transformer test)" "boot=text quiet storytest$LIVE_ARG"
        ;;
    qwen4)
        emit_entry "LoricaOS (Qwen4)" "boot=text qwen4"
        ;;
    compute)
        emit_entry "LoricaOS (CPU compute)" "boot=text quiet computetest$LIVE_ARG"
        ;;
    selftest)
        emit_entry "LoricaOS (selftest)" "boot=text quiet selftest$LIVE_ARG"
        ;;
    ffsmoke)
        emit_entry "LoricaOS (ffsmoke)" "boot=text quiet ffsmoke$LIVE_ARG"
        ;;
    infer)
        # No explicit boot= — exercises vigil's mode inference (graphical iff
        # the compositor is installed). Used by the desktop-package test to
        # prove a box with the graphical stack present comes up to the greeter
        # exactly as it would on the reboot after `herald install desktop`.
        emit_entry "LoricaOS (infer)" "quiet$LIVE_ARG"
        ;;
    server)
        # Live server ISO: explicit text console — this is the installer
        # environment and has no compositor to boot into.
        emit_entry "LoricaOS Server" "boot=text quiet$LIVE_ARG"
        ;;
    server-installed)
        # Installed server: deliberately NO explicit boot= mode. vigil then
        # infers the mode from whether the graphical stack is present — a bare
        # server has no compositor and comes up to a text login, but after
        # `herald install desktop` lands /bin/bastion the next boot brings up
        # the greeter, with no bootloader edit. (LIVE_ARG is empty here.)
        emit_entry "LoricaOS Server" "quiet$LIVE_ARG"
        emit_old_entry
        emit_recovery_entry
        ;;
esac
