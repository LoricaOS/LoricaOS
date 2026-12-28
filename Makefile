# LoricaOS — the operating system built on the Aegis kernel.
# Builds the userland, root filesystem, and bootable ISO. The kernel itself is
# NOT built here: it is fetched as a versioned artifact (see KERNEL_VERSION /
# tools/fetch-kernel.sh). OS and kernel versions are independent.

# ── Versions ────────────────────────────────────────────────────────────────
# This OS release. Stamped into the rootfs (motd, About) via build-rootfs.sh.
LORICA_VERSION := $(shell cat VERSION)
KERNEL_VERSION := $(shell cat KERNEL_VERSION)
export LORICA_VERSION

BUILD  = build
# Both profiles share the server image. The desktop adds the verified GUI
# packages, the live installer and the rootfs-desktop skeleton.
ROOTFS_DESKTOP = $(BUILD)/rootfs-desktop.img
ROOTFS_SERVER  = $(BUILD)/rootfs-server.img

# C++ cross toolchain (used by build/cpptest fixture; provisioned out-of-repo)
CXX_TOOLCHAIN_PREFIX ?= /opt/aegis-cxx
CXX_TOOLCHAIN_CACHE  ?= /opt/xtc
export CXX_TOOLCHAIN_PREFIX CXX_TOOLCHAIN_CACHE
CXX_AEGIS      ?= $(CXX_TOOLCHAIN_PREFIX)/bin/x86_64-buildroot-linux-musl-g++
CXX_FLAGS_AEGIS = -static -O2 -std=c++23 -fno-pie -no-pie

.PHONY: all iso desktop-iso desktop-dev-iso server-iso selftest-iso soak-iso ffsmoke-iso ffsmoke-test microvm-image rootfs build-musl test migration-test clean version curl_bin update-package update-test recovery-test
all: iso

# ── Kernel artifact: fetched, not built ─────────────────────────────────────
# fetch-kernel.sh resolves vendor/aegis-<ver>.elf (local cache) or downloads the
# release for KERNEL_VERSION. KERNEL_STRIPPED is the (already-stripped) kernel
# the ESP image and ISO embed — same variable name the OS rules below expect.
# Pinned AX200 firmware, shipped as the third Limine module.
IWL_FW := vendor/iwlwifi-cc-a0-59.ucode
$(IWL_FW): tools/fetch-iwlwifi.sh
	bash tools/fetch-iwlwifi.sh $@

KERNEL_STRIPPED = $(BUILD)/aegis-stripped.elf
# Export only explicitly supplied overrides (including empty ones, which fail).
# Environment transport preserves paths with spaces/quotes without shell eval.
ifneq ($(origin LOCAL_KERNEL),undefined)
export LOCAL_KERNEL
endif
ifneq ($(origin LOCAL_KERNEL_SHA256),undefined)
export LOCAL_KERNEL_SHA256
endif
# Always verify and atomically recopy the selected artifact, even when the
# destination exists. This also forces consumers (including the manifest's
# update payload) to rebuild when switching inputs or returning to a release.
# Mark the file target itself phony: equal/coarse timestamps must not let a
# consumer retain old bytes after an otherwise successful kernel selection.
.PHONY: $(KERNEL_STRIPPED)
$(KERNEL_STRIPPED): KERNEL_VERSION tools/kernel.sha256 tools/fetch-kernel.sh
	bash tools/fetch-kernel.sh "$(KERNEL_VERSION)" "$@"

# ── User program builds ─��──────────────────────────────────���────────────────
# musl shared library (dynamic linker)
MUSL_BUILT = build/musl-dynamic/usr/lib/libc.so

$(MUSL_BUILT): tools/build-musl.sh tools/patch-musl-aegis.py
	bash tools/build-musl.sh

build-musl: $(MUSL_BUILT)

# Simple user programs: depend only on musl, built by their own Makefile.
# Add new programs here — that's it. No other list to update.
#
# NOTE: the unprivileged coreutils (ls/cat/cp/grep/ps/find/...) were peeled to
# the LoricaOS/coreutils repo and are fetched as a package — see COREUTILS_VERSION
# + tools/fetch-coreutils.sh. What stays here is the trusted base (init/shell/
# login/auth/admin/system-control/network) and the in-tree test/stress suite.
SIMPLE_USER_PROGS = \
    shutdown reboot aegisctl login stsh httpd sshd nettest polltest poll-test sockreftest fdpasstest contresume spawnleak \
    hostname ip \
    smpstress futexstress mmfaultstress elffuzz sysfuzz fduaf blkuaf extabtest vforkstress dltest captest cowtest stresstest \
    perfbench-ipc forkbench schedverify selftest

# The parent tracks inputs the submakes don't see (including musl and compiler
# flags in each Makefile). Once a program is stale, force its compile/link via
# main.c. Using -B here would also rebuild shared libraries in parallel.
# stsh and the libraries build separate objects, so recompile all of those
# only when a common build input changes. Keep ordinary source edits local.
REBUILD_OBJECTS = $(if $(filter $(MUSL_BUILT) %/Makefile %/libbearssl.a,$?),-B)
BUILD_PROGRAM = $(MAKE) -C $(@D) $(if $(filter stsh.elf,$(@F)),$(REBUILD_OBJECTS),-W main.c)

# Generate rules: user/bin/foo/foo.elf depends on musl AND its own sources,
# so editing any .c/.h under user/bin/foo triggers a rebuild.  Without the
# wildcard dep, a stale .elf gets silently packed into the rootfs.
define SIMPLE_USER_RULE
user/bin/$(1)/$(1)$(2): $$(MUSL_BUILT) $$(wildcard user/bin/$(1)/*.c) $$(wildcard user/bin/$(1)/*.h) user/bin/$(1)/Makefile
	+$$(BUILD_PROGRAM)
endef
$(foreach p,$(SIMPLE_USER_PROGS),$(eval $(call SIMPLE_USER_RULE,$(p),.elf)))

user/bin/stsh/stsh.elf user/bin/login/login.elf: user/lib/libinstall/admin_targets.h
user/bin/login/login.elf: user/lib/libauth/libauth.a user/lib/libinstall/password_input.h
user/bin/vigil/vigil user/bin/vigictl/vigictl: user/lib/vigil_control.h
user/bin/vigil/vigil: user/lib/first_boot.h
user/bin/vigil/vigil user/bin/lorica-recover/lorica-recover.elf: user/lib/aegis_power.h
user/bin/dhcp/dhcp user/bin/ip/ip.elf user/bin/nettest/nettest.elf user/bin/dltest/dltest.elf: user/lib/aegis_netcfg.h
user/bin/nettest/nettest.elf user/bin/dltest/dltest.elf: user/lib/tcp_probe.h
BOOT_CMDLINE_PROGS = lorica-recover smpstress futexstress mmfaultstress vforkstress dltest perfbench-ipc forkbench selftest
user/bin/vigil/vigil $(foreach p,$(BOOT_CMDLINE_PROGS),user/bin/$(p)/$(p).elf): user/lib/boot_cmdline.h

build/ffmpeg-install/lib/libavformat.a: tools/build-ffmpeg.sh tools/fetch-ffmpeg.sh
	bash tools/build-ffmpeg.sh

user/bin/ffsmoke/ffsmoke.elf: $(MUSL_BUILT) user/bin/ffsmoke/main.c user/bin/ffsmoke/Makefile build/ffmpeg-install/lib/libavformat.a
	+$(BUILD_PROGRAM)

# These programs use their directory name without an ELF suffix.
$(foreach p,vigil vigictl dhcp chronos,$(eval $(call SIMPLE_USER_RULE,$(p))))

# TinySSH (tinysshd) — built static with the HOST musl toolchain via its own
# build (compile-and-run feature detection needs host-native binaries). The
# makekey/printkey outputs are real copies (rootfs copies files, not symlinks).
build/tinyssh/tinysshd build/tinyssh/tinysshd-makekey &: tools/build-tinyssh.sh
	bash tools/build-tinyssh.sh

# herald — package manager. Links BearSSL (already built for curl) and embeds
# the PRODUCTION trust anchor. tools/herald-keys/trusted_key.h is committed
# (public point only) and pins the anchor permanently; keygen copies it into
# build/ so `make clean`/`git clean` can never mint a new anchor and orphan the
# deployed repo. Only falls back to a generated dev key if the committed anchor
# is absent. (The matching private key is gitignored, kept on the repo host.)
build/herald-keys/trusted_key.h: tools/herald-keygen.sh tools/herald-keys/trusted_key.h
	bash tools/herald-keygen.sh

# Both archives compile install_elevate.o. Finish the library build before
# Herald's submake can request the standalone authorization archive.
user/bin/herald/herald.elf: user/lib/libinstall/libinstall.a $(wildcard user/bin/herald/*.c) $(wildcard user/bin/herald/*.h) user/bin/herald/Makefile build/herald-keys/trusted_key.h build/bearssl-install/lib/libbearssl.a $(MUSL_BUILT)
	+$(BUILD_PROGRAM)

user/bin/lorica-update/lorica-update.elf: user/bin/lorica-update/main.c user/bin/lorica-update/Makefile user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	+$(BUILD_PROGRAM)

user/bin/lorica-recover/lorica-recover.elf: user/bin/lorica-recover/main.c user/bin/lorica-recover/Makefile user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	+$(BUILD_PROGRAM)

# Signed sample package "hello" — optional demo, signed with the
# production key whose public half is embedded in /bin/herald. The payload is
# deliberately 300 KB: it exceeds the 12 direct + 256 single-indirect blocks
# (at 1 KiB blocks, ~274 KB) so installing it exercises ext2 double-indirect
# block-write allocation end-to-end.
#
# Skipped cleanly when the PRIVATE signing key is absent (CI / a fresh clone:
# only the public anchor is committed). It can't be prod-signed without the key,
# and a dev-signed copy wouldn't verify against the embedded prod anchor — so
# the manifest treats only this demo and its signature as optional herald files.
build/herald-sample.hpkg: tools/herald-pack.sh tools/herald-keygen.sh build/herald-keys/trusted_key.h
	@if [ ! -f build/herald-keys/herald-dev.key ]; then \
	    echo "[herald-sample] no signing key — skipping demo fixture (keyless/CI build)"; \
	else \
	    rm -rf build/herald-sample; \
	    mkdir -p build/herald-sample/apps/hello; \
	    printf 'id=hello\nname=Hello\nversion=1.0.0\nexec=hello\n' > build/herald-sample/manifest; \
	    yes AEGIS | head -c 300000 > build/herald-sample/apps/hello/hello; \
	    printf 'name=Hello\nexec=hello\n' > build/herald-sample/apps/hello/app.ini; \
	    bash tools/herald-pack.sh build/herald-sample build/herald-sample.hpkg; \
	fi
# .sig is produced as a side effect of packing the .hpkg (no separate recipe).
build/herald-sample.hpkg.sig: build/herald-sample.hpkg

# The migration guest exercises exceptions, RTTI, STL and iostreams on Aegis.
build/cpptest: user/bin/cpptest/main.cpp tools/setup-cxx-toolchain.sh
	@mkdir -p $(@D)
	sh tools/setup-cxx-toolchain.sh
	$(CXX_AEGIS) $(CXX_FLAGS_AEGIS) -o $@ $<

# Static /bin/sh uses the host musl toolchain.
user/bin/shell/shell.elf: user/bin/shell/main.c user/bin/shell/Makefile
	+$(BUILD_PROGRAM)

# Libraries
user/lib/glyph/libglyph.a: $(wildcard user/lib/glyph/*.c user/lib/glyph/*.h) user/lib/glyph/Makefile $(MUSL_BUILT)
	$(MAKE) -C user/lib/glyph $(REBUILD_OBJECTS)

user/lib/libauth/libauth.a: user/lib/libauth/auth.c user/lib/libauth/auth.h user/lib/libauth/Makefile $(MUSL_BUILT)
	$(MAKE) -C user/lib/libauth $(REBUILD_OBJECTS)

user/lib/libinstall/libinstall.a: $(wildcard user/lib/libinstall/*.c user/lib/libinstall/*.h) user/lib/first_boot.h user/lib/aegis_sync.h user/lib/libinstall/Makefile $(MUSL_BUILT) build/bearssl-install/lib/libbearssl.a
	$(MAKE) -C user/lib/libinstall $(REBUILD_OBJECTS) libinstall.a libelevate.a

# Programs with extra library dependencies. The graphical stack (lumen, bastion,
# citadel-dock, applications, and the GUI apps) is no longer built here — it is
# fetched as herald packages and assembled into the desktop rootfs (see
# tools/fetch-components.sh + tools/assemble-desktop-rootfs.sh). Only the
# installer + gui-installer remain in-tree; gui-installer is the live-only
# graphical installer and the lone remaining consumer of libglyph.
user/bin/installer/installer.elf: user/bin/installer/main.c user/bin/installer/Makefile user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	+$(BUILD_PROGRAM)

user/bin/adminpw/adminpw.elf: user/bin/adminpw/main.c user/bin/adminpw/Makefile user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	+$(BUILD_PROGRAM)

user/bin/useradd/useradd.elf: user/bin/useradd/main.c user/bin/useradd/Makefile user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	+$(BUILD_PROGRAM)

user/bin/gui-installer/gui-installer.elf: user/bin/gui-installer/main.c user/bin/gui-installer/Makefile user/lib/glyph/libglyph.a user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	+$(BUILD_PROGRAM)

# BearSSL + curl (external builds)
build/bearssl-install/lib/libbearssl.a:
	bash tools/build-bearssl.sh

build/curl/curl: build/bearssl-install/lib/libbearssl.a
	bash tools/build-curl.sh

curl_bin: build/curl/curl

# Rune text editor (external Rust build)
user/bin/rune:
	bash tools/build-rune.sh

# ── Limine bootloader: host tool + installer ESP image ──────────────────
LIMINE_DIR = tools/limine
LIMINE_BIN = $(BUILD)/limine

# Limine binaries are fetched (pinned in $(LIMINE_DIR)/VERSION), not vendored.
# The stamp runs the fetch once; every limine file depends on it, so the ESP +
# ISO rules pull it in transitively (they already list limine files as prereqs).
LIMINE_STAMP = $(LIMINE_DIR)/.fetched
$(LIMINE_STAMP): tools/fetch-limine.sh $(LIMINE_DIR)/VERSION
	sh tools/fetch-limine.sh
	@touch $@
$(LIMINE_DIR)/limine.c $(LIMINE_DIR)/limine-bios-hdd.h $(LIMINE_DIR)/limine-bios.sys \
$(LIMINE_DIR)/limine-bios-cd.bin $(LIMINE_DIR)/limine-uefi-cd.bin \
$(LIMINE_DIR)/BOOTX64.EFI $(LIMINE_DIR)/BOOTIA32.EFI: $(LIMINE_STAMP)
ESP_DESKTOP = $(BUILD)/esp-desktop.img
ESP_SERVER  = $(BUILD)/esp-server.img
RECOVERY_ROOTFS = $(BUILD)/recovery-rootfs.img
HOSTCC    ?= cc

# Build Limine's host tool from the vendored source (used by `limine bios-install`).
$(LIMINE_BIN): $(LIMINE_DIR)/limine.c $(LIMINE_DIR)/limine-bios-hdd.h
	@mkdir -p $(BUILD)
	$(HOSTCC) -std=c99 -O2 -I$(LIMINE_DIR) -o $@ $(LIMINE_DIR)/limine.c

# With SOURCE_DATE_EPOCH, mtools still uses local time and a random serial,
# and xorriso defaults to the staging files' mtimes. Use each boot menu to
# distinguish the media IDs, including Limine's random 4-byte MBR disk ID.
ifneq ($(strip $(SOURCE_DATE_EPOCH)),)
$(BUILD)/%.iso $(BUILD)/esp-%.img: export TZ := UTC
# FAT starts in 1980. xorriso treats a zero file date as "keep the mtime".
FAT_TIME = SOURCE_DATE_EPOCH=$$(test "$$SOURCE_DATE_EPOCH" -ge 315532800 && echo "$$SOURCE_DATE_EPOCH" || echo 315532800)
ESP_SERIAL = -N $$(cksum < $(1).conf | awk '{printf "%08x", $$1}')
ISO_DATES = --set_all_file_dates "=$(if $(filter 0,$(SOURCE_DATE_EPOCH)),1,$$SOURCE_DATE_EPOCH)"
SET_ISO_ID = python3 -c 'import sys, zlib; f = open(sys.argv[1], "r+b"); f.seek(440); \
    f.write(zlib.crc32(sys.stdin.buffer.read()).to_bytes(4, "little")); f.close()' \
    $(1) < $(2)/boot/limine/limine.conf
endif

# Installed-system ESP: 8 MiB FAT16 carrying Limine's UEFI binaries, the
# generated installed-mode limine.conf, and current/previous kernel slots. Limine reads
# the kernel from this FAT ESP (boot():/boot/aegis.elf) — reliable, unlike its
# ext2 driver on our rootfs (1 KiB blocks / dir_index). The installer
# raw-copies this image to the target disk's ESP partition unchanged
# (user/lib/libinstall/copy.c); the kernel then mounts the real ext2 root from
# nvme itself.
# Size (16384 x 512B sectors = 8 MiB) MUST stay in lockstep with
# ESP_SIZE_BYTES in user/lib/libinstall/libinstall.h — the installer's GPT
# layout and raw copy both derive from that constant. Content is ~1.3 MiB
# (BOOTX64.EFI + two 3 MiB kernel slots + limine.conf); 8 MiB leaves headroom and
# clears the FAT16 minimum-cluster floor.
# $(1)=ESP image  $(2)=gen-limine installed-mode (installed | server-installed).
# The installed-boot menu differs by profile: desktop defaults to graphical,
# server is text-only (no compositor to boot into).
define ESP_RULE
	@mkdir -p $(BUILD)
	cp $(KERNEL_STRIPPED) $(1).kernel-slot
	@test $$(stat -c %s $(1).kernel-slot) -le 3145728 || { echo 'kernel exceeds 3 MiB ESP slot' >&2; exit 1; }
	truncate -s 3M $(1).kernel-slot
	KERNEL_HASH=$$(tools/blake2b.sh $(1).kernel-slot) \
	OLD_KERNEL_HASH=$$(tools/blake2b.sh $(1).kernel-slot) \
	RECOVERY_HASH=$$(tools/blake2b.sh $(RECOVERY_ROOTFS)) \
	sh tools/gen-limine-conf.sh $(2) > $(1).conf
	$(FAT_TIME) mformat -i $(1) -C -T 16384 -c 1 $(ESP_SERIAL) ::
	$(FAT_TIME) mmd -i $(1) ::EFI
	$(FAT_TIME) mmd -i $(1) ::EFI/BOOT
	$(FAT_TIME) mmd -i $(1) ::boot
	SECURE_BOOT_KEY='$(SECURE_BOOT_KEY)' SECURE_BOOT_CERT='$(SECURE_BOOT_CERT)' tools/prepare-limine-efi.sh $(LIMINE_DIR)/BOOTX64.EFI $(1).conf $(1).BOOTX64.EFI
	SECURE_BOOT_KEY='$(SECURE_BOOT_KEY)' SECURE_BOOT_CERT='$(SECURE_BOOT_CERT)' tools/prepare-limine-efi.sh $(LIMINE_DIR)/BOOTIA32.EFI $(1).conf $(1).BOOTIA32.EFI
	$(FAT_TIME) mcopy -i $(1) $(1).BOOTX64.EFI ::EFI/BOOT/BOOTX64.EFI
	$(FAT_TIME) mcopy -i $(1) $(1).BOOTIA32.EFI ::EFI/BOOT/BOOTIA32.EFI
	rm -f $(1).BOOTX64.EFI $(1).BOOTIA32.EFI
	$(FAT_TIME) mcopy -i $(1) $(1).kernel-slot ::boot/aegis.elf
	$(FAT_TIME) mcopy -i $(1) $(1).kernel-slot ::boot/aegis.old
	rm -f $(1).kernel-slot
	$(FAT_TIME) mcopy -i $(1) $(RECOVERY_ROOTFS) ::boot/recovery.img
	$(FAT_TIME) mcopy -i $(1) $(1).conf ::limine.conf
endef

$(RECOVERY_ROOTFS): user/bin/lorica-recover/lorica-recover.elf tools/build-recovery-rootfs.sh tools/rootfs-common.sh
	bash tools/build-recovery-rootfs.sh $@

# Use the selected kernel's identity in both the rootfs and update package.
# Only fetch-kernel.sh can accept a local hash, before this rule runs.
build/kernel-version: $(KERNEL_STRIPPED)
	@if test -f build/.kernel-local; then \
	    printf 'local-%.12s\n' "$$LOCAL_KERNEL_SHA256" | tr A-F a-f > $@; \
	else cp build/.kernel-version $@; fi

build/lorica-release: VERSION build/kernel-version
	@printf 'NAME=LoricaOS\nVERSION=%s\nKERNEL_VERSION=%s\n' '$(LORICA_VERSION)' "$$(cat build/kernel-version)" > $@

build/lorica-release.db: VERSION
	@mkdir -p build
	@printf 'loricaos-release\t%s\t\tbuilt-in\n' '$(LORICA_VERSION)' > $@

update-package: build/lorica-release user/bin/herald/herald.elf
	bash tools/make-update-package.sh

update-test: update-package $(ESP_SERVER) user/bin/lorica-update/lorica-update.elf build/curl/curl
	bash tools/test-system-update.sh

recovery-test: $(RECOVERY_ROOTFS) $(ESP_SERVER) $(ROOTFS_SERVER)
	bash tools/test-recovery-rootfs.sh
	bash tools/test-ext2-repair.sh
	@test "$$(tools/gen-limine-conf.sh server-installed | sed -n 's/^timeout: //p')" = 3
	@tools/gen-limine-conf.sh server-installed | grep -q 'recovery.img'
	bash tools/recovery-boot-test.sh

$(ESP_DESKTOP): $(LIMINE_DIR)/BOOTX64.EFI $(LIMINE_DIR)/BOOTIA32.EFI $(LIMINE_BIN) $(KERNEL_STRIPPED) $(RECOVERY_ROOTFS) tools/gen-limine-conf.sh
	$(call ESP_RULE,$@,installed)

$(ESP_SERVER): $(LIMINE_DIR)/BOOTX64.EFI $(LIMINE_DIR)/BOOTIA32.EFI $(LIMINE_BIN) $(KERNEL_STRIPPED) $(RECOVERY_ROOTFS) tools/gen-limine-conf.sh
	$(call ESP_RULE,$@,server-installed)

# ── ISO construction (Limine: BIOS + UEFI from one image) ───────────────
# Every live ISO stages the same kernel, firmware and bootloader inputs.
LIVE_ISO_INPUTS = $(KERNEL_STRIPPED) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh

# $(1)=ISO output  $(2)=staging dir  $(3)=gen-limine live-mode
# $(4)=rootfs image  $(5)=ESP image
define LIMINE_ISO_RULE
	@rm -rf $(2)
	@mkdir -p $(2)/boot/limine $(2)/EFI/BOOT
	cp $(KERNEL_STRIPPED) $(2)/boot/aegis.elf
	cp $(4) $(2)/boot/rootfs.img
	cp $(5) $(2)/boot/esp.img
	$(if $(IWL_FW),cp $(IWL_FW) $(2)/boot/iwlwifi.ucode,@true)
	KERNEL_HASH=$$(tools/blake2b.sh $(2)/boot/aegis.elf) \
	ROOTFS_HASH=$$(tools/blake2b.sh $(2)/boot/rootfs.img) \
	ESP_HASH=$$(tools/blake2b.sh $(2)/boot/esp.img) \
	FW_HASH=$$(tools/blake2b.sh $(2)/boot/iwlwifi.ucode) \
	$(if $(IWL_FW),WITH_FW=1 )sh tools/gen-limine-conf.sh $(3) > $(2)/boot/limine/limine.conf
	cp $(LIMINE_DIR)/limine-bios.sys $(LIMINE_DIR)/limine-bios-cd.bin $(LIMINE_DIR)/limine-uefi-cd.bin $(2)/boot/limine/
	SECURE_BOOT_KEY='$(SECURE_BOOT_KEY)' SECURE_BOOT_CERT='$(SECURE_BOOT_CERT)' tools/prepare-limine-efi.sh $(LIMINE_DIR)/BOOTX64.EFI $(2)/boot/limine/limine.conf $(2)/EFI/BOOT/BOOTX64.EFI
	SECURE_BOOT_KEY='$(SECURE_BOOT_KEY)' SECURE_BOOT_CERT='$(SECURE_BOOT_CERT)' tools/prepare-limine-efi.sh $(LIMINE_DIR)/BOOTIA32.EFI $(2)/boot/limine/limine.conf $(2)/EFI/BOOT/BOOTIA32.EFI
	cp $(LIMINE_DIR)/limine-uefi-cd.bin $(2)/boot/limine/uefi-boot.img
	$(FAT_TIME) mcopy -o -i $(2)/boot/limine/uefi-boot.img $(2)/EFI/BOOT/BOOTX64.EFI ::EFI/BOOT/BOOTX64.EFI
	$(FAT_TIME) mcopy -o -i $(2)/boot/limine/uefi-boot.img $(2)/EFI/BOOT/BOOTIA32.EFI ::EFI/BOOT/BOOTIA32.EFI
	xorriso -as mkisofs -R -r -J $(ISO_DATES) \
	    -b boot/limine/limine-bios-cd.bin \
	    -no-emul-boot -boot-load-size 4 -boot-info-table \
	    --efi-boot boot/limine/uefi-boot.img \
	    -efi-boot-part --efi-boot-image \
	    --protective-msdos-label \
	    $(2) -o $(1)
	$(LIMINE_BIN) bios-install $(1)
	$(SET_ISO_ID)
endef

# ── The two production ISOs ─────────────────────────────────────────────────
$(BUILD)/loricaos-desktop.iso: $(LIVE_ISO_INPUTS) $(ROOTFS_DESKTOP) $(ESP_DESKTOP)
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/desktop-isodir,live,$(ROOTFS_DESKTOP),$(ESP_DESKTOP))

$(BUILD)/loricaos-server.iso: $(LIVE_ISO_INPUTS) $(ROOTFS_SERVER) $(ESP_SERVER)
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/server-isodir,server,$(ROOTFS_SERVER),$(ESP_SERVER))

desktop-iso: $(BUILD)/loricaos-desktop.iso
server-iso:  $(BUILD)/loricaos-server.iso
iso: desktop-iso server-iso

# Firecracker / cloud-hypervisor / qemu-microvm image: the Aegis microvm kernel
# + the server rootfs.ext2 + a runnable vm.json, packaged as a tarball. See
# tools/build-microvm-image.sh.
microvm-image:
	bash tools/build-microvm-image.sh

# ── Developer / boot-profiling desktop ISO (NOT shipped) ─────────────────────
# Same desktop rootfs (autologin already baked into ROOTFS_DESKTOP below), but a
# NON-quiet cmdline (dev mode) so vigil's [UBOOT] timeline + service logs reach
# the serial console for profiling. Build:  make desktop-dev-iso
$(BUILD)/loricaos-desktop-dev.iso: $(LIVE_ISO_INPUTS) $(ROOTFS_DESKTOP) $(ESP_DESKTOP)
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/desktop-dev-isodir,dev,$(ROOTFS_DESKTOP),$(ESP_DESKTOP))

desktop-dev-iso: $(BUILD)/loricaos-desktop-dev.iso

# Self-test ISO: the desktop image (carries captest), kernel cmdline `selftest`
# so vigil runs the userland security probe (/bin/selftest -> /bin/captest).
$(BUILD)/loricaos-test.iso: $(LIVE_ISO_INPUTS) $(ROOTFS_DESKTOP) $(ESP_DESKTOP)
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/selftest-isodir,selftest,$(ROOTFS_DESKTOP),$(ESP_DESKTOP))
selftest-iso: $(BUILD)/loricaos-test.iso

# Only this test image asks Vigil to run the gated posix_spawn regression.
$(BUILD)/loricaos-migration.iso: $(LIVE_ISO_INPUTS) $(ROOTFS_SERVER) $(ESP_SERVER)
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/migration-isodir,migration,$(ROOTFS_SERVER),$(ESP_SERVER))

migration-test: $(BUILD)/loricaos-migration.iso
	python3 tools/migration-servertest.py $<

# FFmpeg-port smoke ISO: server image (ffsmoke + its media live in the base
# manifest), kernel cmdline `ffsmoke` so vigil decodes a real H.264 mp4 on
# Aegis. Media + full run: tools/ffsmoke-test.sh. Not a release artifact.
$(BUILD)/loricaos-ffsmoke.iso: $(LIVE_ISO_INPUTS) $(ROOTFS_SERVER) $(ESP_SERVER)
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/ffsmoke-isodir,ffsmoke,$(ROOTFS_SERVER),$(ESP_SERVER))
ffsmoke-iso: $(BUILD)/loricaos-ffsmoke.iso

# Graphical stability soak ISO: desktop image, kernel cmdline `stresssoak` +
# boot=graphical, so vigil auto-runs /bin/stresstest inside a real graphical
# session. Auto-boots (timeout 0). Not a release artifact — a soak harness.
$(BUILD)/loricaos-soak.iso: $(LIVE_ISO_INPUTS) $(ROOTFS_DESKTOP) $(ESP_DESKTOP)
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/soak-isodir,soak,$(ROOTFS_DESKTOP),$(ESP_DESKTOP))
soak-iso: $(BUILD)/loricaos-soak.iso

# Manifest + skeleton sources, per layer. A rootfs rebuilds when any binary it
# packs OR any skeleton file (cap policies, vigil services, /etc) changes.
MANIFEST_SRCS_BASE    := $(shell grep -v '^\#' rootfs.manifest 2>/dev/null | awk 'NF>=2 {print $$1}')
SKELETON_FILES_BASE    := $(shell find rootfs         -type f 2>/dev/null)
# rootfs-desktop/ now holds only the gui-installer bundle skeleton (app.ini +
# caps.d); the rest of the graphical stack is fetched as packages. The desktop
# rootfs is assembled, not built from a manifest, so there is no desktop manifest.
DESKTOP_FONTS := assets/LoricaSans-Regular.ttf assets/LoricaMono-Regular.ttf
SKELETON_FILES_DESKTOP := $(shell find rootfs-desktop -type f 2>/dev/null)

# Coreutils are a fetched artifact (LoricaOS/coreutils), not built in-tree. The
# fetch unpacks coreutils.hpkg's /bin payload into vendor/coreutils/bin/; the
# rootfs.manifest entries point there, so MANIFEST_SRCS_BASE lists those files as
# prereqs and this pattern rule satisfies them from the fetch stamp.
vendor/coreutils/.fetched: COREUTILS_VERSION tools/fetch-coreutils.sh
	bash tools/fetch-coreutils.sh
vendor/coreutils/bin/%: vendor/coreutils/.fetched
	@test -f '$@' || { echo "coreutils: $@ missing from fetched package" >&2; exit 1; }

# The manifest needs this path even on ordinary boots. Only ffsmoke-test
# generates media, replacing an empty placeholder and preserving a supplied clip.
build/ffsmoke-media/clip.mp4:
	@mkdir -p $(@D)
	@: > $@

# The ESP boots the kernel. The copy under /etc/aegis/update is the update payload.
$(ROOTFS_SERVER): rootfs.manifest tools/build-rootfs.sh tools/rootfs-common.sh $(MANIFEST_SRCS_BASE) $(SKELETON_FILES_BASE)
	AEGIS_PROFILE=server bash tools/build-rootfs.sh $@

# The desktop rootfs is ASSEMBLED from fetched component packages (the released
# .hpkgs of the per-component LoricaOS repos), not compiled from in-tree graphical
# source. fetch-components downloads + unpacks them into an overlay + emits the
# herald db; make-desktop-meta adds the `desktop` meta-package; assemble layers
# the overlay + the in-tree gui-installer + the db onto the server base.
# Recheck cached payloads on every assembly. A failed fetch or metadata
# step can leave an incomplete overlay, which must never count as current.
.PHONY: $(BUILD)/desktop-overlay.db
$(BUILD)/desktop-overlay.db: VERSION tools/components.list tools/fetch-components.sh tools/make-desktop-meta.sh build/herald-keys/trusted_key.h
	bash tools/fetch-components.sh
	bash tools/make-desktop-meta.sh --image

# The desktop rootfs bakes /etc/aegis/autologin=live so the LIVE ISO boots
# straight to the desktop (no greeter friction on a "try it" boot). This is the
# one sanctioned default. The installer removes it before copying the live
# root to disk. See docs/autologin.md.
$(ROOTFS_DESKTOP): $(ROOTFS_SERVER) $(BUILD)/desktop-overlay.db user/bin/gui-installer/gui-installer.elf $(SKELETON_FILES_DESKTOP) tools/assemble-desktop-rootfs.sh \
                   $(DESKTOP_FONTS) tools/stage-desktop-fonts.sh tools/rootfs-common.sh
	AUTOLOGIN=live bash tools/assemble-desktop-rootfs.sh $@

rootfs: $(ROOTFS_DESKTOP) $(ROOTFS_SERVER)

# ── Tests ───────────────────────────────────────────────────────────────────
# (1) desktop ISO  -> GUI greeter ("[BASTION] greeter ready").
# (2) server  ISO  -> text login prompt with no graphical services starting.
# (3) selftest ISO -> "[CAPTEST] ALL PASS" (userland capability model).
test: desktop-iso server-iso $(BUILD)/loricaos-test.iso
	bash tools/ostest.sh $(BUILD)/loricaos-desktop.iso
	bash tools/servertest.sh $(BUILD)/loricaos-server.iso
	bash tools/selftest.sh $(BUILD)/loricaos-test.iso

# Check H.264 conversion and AAC playback on Aegis. Generating a missing
# test clip requires a host ffmpeg with libx264.
ffsmoke-test:
	bash tools/ffsmoke-test.sh

version:
	@echo "LoricaOS $(LORICA_VERSION) (kernel $(KERNEL_VERSION))"

clean:
	rm -rf $(BUILD)/loricaos-desktop.iso $(BUILD)/loricaos-server.iso $(BUILD)/loricaos-test.iso \
	       $(BUILD)/loricaos-migration.iso $(BUILD)/migration-isodir \
	       $(BUILD)/loricaos-desktop-dev.iso $(BUILD)/desktop-dev-isodir \
	       $(BUILD)/desktop-isodir $(BUILD)/server-isodir $(BUILD)/selftest-isodir \
	       $(BUILD)/rootfs-desktop.img $(BUILD)/rootfs-server.img \
	       $(RECOVERY_ROOTFS) \
	       $(BUILD)/esp-desktop.img $(BUILD)/esp-server.img \
	       $(BUILD)/esp-desktop.img.conf $(BUILD)/esp-server.img.conf
