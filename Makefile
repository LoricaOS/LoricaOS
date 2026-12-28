# LoricaOS — the operating system built on the Aegis kernel.
# Builds the userland, root filesystem, and bootable ISO. The kernel itself is
# NOT built here: it is fetched as a versioned artifact (see KERNEL_VERSION /
# tools/fetch-kernel.sh). OS and kernel versions are independent.

# Match standalone build scripts and propagate the OS revision to sub-makes.
ifndef SOURCE_DATE_EPOCH
SOURCE_DATE_EPOCH := $(shell bash -c 'source tools/build-env.sh && echo "$$SOURCE_DATE_EPOCH"')
endif
export SOURCE_DATE_EPOCH
override export TZ := UTC
override export LC_ALL := C
export PATH := $(PATH):/usr/sbin:/sbin

# ── Versions ────────────────────────────────────────────────────────────────
# This OS release. Stamped into the rootfs (motd, About) via build-rootfs.sh.
AEGIS_OS_VERSION := $(shell cat VERSION 2>/dev/null || echo 0.0.0)
# The Aegis kernel version this OS build runs on (fetched, not built).
KERNEL_VERSION   := $(shell cat KERNEL_VERSION 2>/dev/null || echo 0.0.0)
# build-rootfs.sh reads LORICA_VERSION for the motd/About strings. Deliberately
# NOT named AEGIS_VERSION: the aegis kernel repo's own Makefile already uses
# that exact name for the KERNEL's version (an unrelated number — OS and
# kernel versions are independent, per the note above) — every component
# repo's own Makefile (lumen, bastion, ...) also uses AEGIS_VERSION for ITS
# OWN version. Three different meanings under one name was the direct cause
# of lumen's About window showing its own component version instead of the
# actual LoricaOS release.
LORICA_VERSION   := $(AEGIS_OS_VERSION)
export LORICA_VERSION

BUILD  = build
# Two production profiles share one source tree (Phase 1 of the graphical peel):
#   desktop — full graphical stack (rootfs + rootfs-desktop skeletons/manifests)
#   server  — no graphical anything (rootfs/rootfs.manifest only)
ROOTFS_DESKTOP = $(BUILD)/rootfs-desktop.img
ROOTFS_SERVER  = $(BUILD)/rootfs-server.img

# C++ cross toolchain (used by build/cpptest fixture; provisioned out-of-repo)
CXX_TOOLCHAIN_PREFIX ?= /opt/aegis-cxx
CXX_TOOLCHAIN_CACHE  ?= /opt/xtc
export CXX_TOOLCHAIN_PREFIX CXX_TOOLCHAIN_CACHE
CXX_AEGIS      ?= $(CXX_TOOLCHAIN_PREFIX)/bin/x86_64-buildroot-linux-musl-g++
CXX_FLAGS_AEGIS = -static -O2 -std=c++23 -fno-pie -no-pie

.PHONY: all iso desktop-iso desktop-dev-iso server-iso selftest-iso soak-iso ffsmoke-iso ffsmoke-test microvm-image rootfs build-musl test clean version curl_bin update-package update-test recovery-test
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
MUSL_GCC   = $(CURDIR)/build/musl-dynamic/usr/bin/musl-gcc

build/musl-dynamic/usr/lib/libc.so:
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

# Generate rules: user/bin/foo/foo.elf depends on musl AND its own sources,
# so editing any .c/.h under user/bin/foo triggers a rebuild.  Without the
# wildcard dep, a stale .elf gets silently packed into the rootfs.
define SIMPLE_USER_RULE
user/bin/$(1)/$(1).elf: $$(MUSL_BUILT) $$(wildcard user/bin/$(1)/*.c) $$(wildcard user/bin/$(1)/*.h) user/bin/$(1)/Makefile
	$$(MAKE) -C user/bin/$(1)
endef
$(foreach p,$(SIMPLE_USER_PROGS),$(eval $(call SIMPLE_USER_RULE,$(p))))

user/bin/stsh/stsh.elf user/bin/login/login.elf: user/lib/libinstall/admin_targets.h
user/bin/login/login.elf: user/lib/libauth/libauth.a

user/lib/compute/libcompute.a: $(wildcard user/lib/compute/*.[ch]) user/lib/compute/Makefile $(MUSL_BUILT)
	$(MAKE) -C user/lib/compute

user/lib/transformer/libtransformer.a: $(wildcard user/lib/transformer/*.[ch]) user/lib/transformer/Makefile user/lib/compute/libcompute.a
	$(MAKE) -C user/lib/transformer

user/bin/story/story.elf user/bin/story/storyd.elf user/bin/story/storytest.elf user/bin/story/storytest-gpu.elf: $(wildcard user/bin/story/*.[ch]) user/bin/story/Makefile tools/transformer/boot.c user/lib/transformer/libtransformer.a user/lib/compute/libcompute.a
	$(MAKE) -C user/bin/story $(@F)

user/bin/story/storycontext.elf user/bin/story/storycontext-cpu.elf: tools/transformer/context.c $(wildcard user/bin/story/*.[ch]) user/bin/story/Makefile user/lib/transformer/libtransformer.a user/lib/compute/libcompute.a
	$(MAKE) -C user/bin/story $(@F)

user/bin/story/storylatency.elf: tools/transformer/latency.c $(wildcard user/bin/story/*.[ch]) user/bin/story/Makefile user/lib/transformer/libtransformer.a user/lib/compute/libcompute.a
	$(MAKE) -C user/bin/story $(@F)

user/bin/story/storychat.elf: tools/transformer/chat.c user/bin/story/wire.c user/bin/story/wire.h user/bin/story/Makefile $(MUSL_BUILT)
	$(MAKE) -C user/bin/story $(@F)

user/bin/story/storycapacity.elf: tools/transformer/capacity.c user/bin/story/Makefile $(MUSL_BUILT)
	$(MAKE) -C user/bin/story $(@F)

user/bin/computetest/computetest.elf: user/bin/computetest/main.c user/bin/computetest/Makefile tools/compute/q4_test.c tools/compute/q8_test.c tools/compute/qk_test.c tools/compute/fp32_test.c user/lib/compute/libcompute.a
	$(MAKE) -C user/bin/computetest

user/bin/stsh/stsh.elf user/bin/login/login.elf user/bin/shell/shell.elf user/bin/vigil/vigil: user/lib/console_session.h
user/bin/ip/ip.elf: user/lib/netcfg.h

build/ffmpeg-install/lib/libavformat.a: tools/build-ffmpeg.sh tools/fetch-ffmpeg.sh $(MUSL_BUILT)
	CC="$(MUSL_GCC)" bash tools/build-ffmpeg.sh

user/bin/ffsmoke/ffsmoke.elf: $(MUSL_BUILT) user/bin/ffsmoke/main.c user/bin/ffsmoke/Makefile build/ffmpeg-install/lib/libavformat.a
	$(MAKE) -C user/bin/ffsmoke

# Programs with non-.elf output names
user/bin/vigil/vigil: user/bin/vigil/main.c user/bin/vigil/Makefile $(MUSL_BUILT)
	$(MAKE) -C user/bin/vigil

user/bin/vigictl/vigictl: user/bin/vigictl/main.c $(MUSL_BUILT)
	$(MAKE) -C user/bin/vigictl

NETWORK_PROFILE := user/lib/network_profile.c user/lib/network_profile.h user/lib/netcfg.h
user/bin/dhcp/dhcp: $(wildcard user/bin/dhcp/*.[ch]) user/bin/dhcp/Makefile $(NETWORK_PROFILE) $(MUSL_BUILT)
	$(MAKE) -C user/bin/dhcp

user/bin/netprofile/netprofile.elf: user/bin/netprofile/main.c user/bin/netprofile/Makefile $(NETWORK_PROFILE) user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	$(MAKE) -C user/bin/netprofile

user/bin/chronos/chronos: user/bin/chronos/main.c user/lib/netcfg.h $(MUSL_BUILT)
	$(MAKE) -C user/bin/chronos

# TinySSH (tinysshd) — built static with the HOST musl toolchain via its own
# build (compile-and-run feature detection needs host-native binaries). The
# makekey/printkey outputs are real copies (rootfs copies files, not symlinks).
build/tinyssh/tinysshd build/tinyssh/tinysshd-makekey &: tools/build-tinyssh.sh tools/build-env.sh
	bash tools/build-tinyssh.sh

# herald — package manager. Links BearSSL (already built for curl) and embeds
# the PRODUCTION trust anchor. tools/herald-keys/trusted_key.h is committed
# (public point only) and pins the anchor permanently; keygen copies it into
# build/ so `make clean`/`git clean` can never mint a new anchor and orphan the
# deployed repo. Only falls back to a generated dev key if the committed anchor
# is absent. (The matching private key is gitignored, kept on the repo host.)
build/herald-keys/trusted_key.h: tools/herald-keygen.sh tools/herald-keys/trusted_key.h
	bash tools/herald-keygen.sh

user/bin/herald/herald.elf: $(wildcard user/bin/herald/*.c) $(wildcard user/bin/herald/*.h) user/bin/herald/Makefile build/herald-keys/trusted_key.h build/bearssl-install/lib/libbearssl.a $(MUSL_BUILT)
	$(MAKE) -C user/bin/herald

user/bin/lorica-update/lorica-update.elf: user/bin/lorica-update/main.c user/bin/lorica-update/Makefile user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	$(MAKE) -C user/bin/lorica-update

user/bin/lorica-recover/lorica-recover.elf: user/bin/lorica-recover/main.c user/bin/lorica-recover/Makefile user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	$(MAKE) -C user/bin/lorica-recover

# Signed sample package "hello" — demo + herald_test fixture, signed with the
# production key whose public half is embedded in /bin/herald. The payload is
# deliberately 300 KB: it exceeds the 12 direct + 256 single-indirect blocks
# (at 1 KiB blocks, ~274 KB) so installing it exercises ext2 double-indirect
# block-write allocation end-to-end.
#
# Skipped cleanly when the PRIVATE signing key is absent (CI / a fresh clone:
# only the public anchor is committed). It can't be prod-signed without the key,
# and a dev-signed copy wouldn't verify against the embedded prod anchor — so
# rather than ship a broken fixture, the keyless diagnostics build omits it.
# The fixture is only needed by herald_test, which runs where the key lives.
build/herald-sample.hpkg: tools/herald-pack.sh tools/build-env.sh tools/herald-keygen.sh build/herald-keys/trusted_key.h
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

# `test` produces TWO binaries — test.elf and bracket.elf (cp of test.elf).
# Listed separately because SIMPLE_USER_RULE only handles one .elf per dir.
user/bin/test/test.elf user/bin/test/bracket.elf: $(wildcard user/bin/test/*.c) user/bin/test/Makefile $(MUSL_BUILT)
	$(MAKE) -C user/bin/test

# cpptest — C++ runtime smoke test (browser-port P1 gate). Built with the
# Aegis C++ cross toolchain; proves exceptions/RTTI/STL/iostream run on Aegis.
build/cpptest: user/bin/cpptest/main.cpp tools/setup-cxx-toolchain.sh
	sh tools/setup-cxx-toolchain.sh
	$(CXX_AEGIS) $(CXX_FLAGS_AEGIS) -o $@ $<

# Static fallback shell
user/bin/shell/shell.elf: user/bin/shell/main.c user/bin/shell/Makefile $(MUSL_BUILT)
	$(MAKE) -C user/bin/shell

# Libraries
user/lib/glyph/libglyph.a: $(wildcard user/lib/glyph/*.c user/lib/glyph/*.h) $(MUSL_BUILT)
	$(MAKE) -C user/lib/glyph

user/lib/libauth/libauth.a: user/lib/libauth/auth.c user/lib/libauth/auth.h user/lib/libauth/Makefile $(MUSL_BUILT)
	$(MAKE) -C user/lib/libauth

user/lib/libinstall/libinstall.a: $(wildcard user/lib/libinstall/*.c user/lib/libinstall/*.h) user/lib/libinstall/Makefile tools/fetch-installer-zlib.sh $(MUSL_BUILT) build/bearssl-install/lib/libbearssl.a
	$(MAKE) -C user/lib/libinstall

# Programs with extra library dependencies. The graphical stack (lumen, bastion,
# citadel-dock, applications, and the GUI apps) is no longer built here — it is
# fetched as herald packages and assembled into the desktop rootfs (see
# tools/fetch-components.sh + tools/assemble-desktop-rootfs.sh). Setup, the
# system administration tools and the boot chime player are image-managed.
user/bin/ipconfig/ipconfig.elf: user/bin/ipconfig/main.c user/bin/ipconfig/Makefile $(NETWORK_PROFILE) user/lib/glyph/libglyph.a user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	$(MAKE) -C user/bin/ipconfig

user/bin/disk-utility/disk-utility.elf: $(wildcard user/bin/disk-utility/*.[ch]) user/bin/disk-utility/Makefile user/lib/glyph/libglyph.a user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	$(MAKE) -C user/bin/disk-utility

user/bin/installer/installer.elf: user/bin/installer/main.c user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	$(MAKE) -C user/bin/installer

user/bin/adminpw/adminpw.elf: user/bin/adminpw/main.c user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	$(MAKE) -C user/bin/adminpw

user/bin/useradd/useradd.elf: user/bin/useradd/main.c user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	$(MAKE) -C user/bin/useradd

user/bin/startup-chime/startup-chime.elf: user/bin/startup-chime/Makefile \
        user/bin/startup-chime/main.c $(wildcard user/lib/glyph/audio/*.[ch]) $(MUSL_BUILT)
	$(MAKE) -C user/bin/startup-chime

user/bin/gui-installer/gui-installer.elf: user/bin/gui-installer/Makefile \
        $(wildcard user/bin/gui-installer/*.[ch] user/lib/glyph/audio/*.[ch]) \
        user/lib/glyph/libglyph.a user/lib/libinstall/libinstall.a $(MUSL_BUILT)
	$(MAKE) -C user/bin/gui-installer

# BearSSL + curl (external builds)
build/bearssl-install/lib/libbearssl.a: $(MUSL_BUILT)
	CC="$(MUSL_GCC)" bash tools/build-bearssl.sh

build/curl/curl: build/bearssl-install/lib/libbearssl.a $(MUSL_BUILT)
	CC="$(MUSL_GCC)" bash tools/build-curl.sh

curl_bin: build/curl/curl

# Rune text editor (external Rust build)
build/rune: tools/build-rune.sh tools/build-env.sh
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

# Only patch a build copy of the verified host tool. During GPT conversion
# bios-install seeds the four MBR ID bytes from the clock. Leave the pinned
# loaders, config enrollment and non-build deployments unchanged.
$(LIMINE_BIN): $(LIMINE_DIR)/limine.c $(LIMINE_DIR)/limine-bios-hdd.h tools/limine-source-date.patch
	@mkdir -p $(BUILD)
	patch --batch --fuzz=0 -o $@.c $< < tools/limine-source-date.patch
	$(HOSTCC) -std=c99 -O2 -I$(LIMINE_DIR) -o $@ $@.c

# FAT dates start in 1980. Earlier epochs otherwise wrap to the next century.
MTOOLS_ENV = SOURCE_DATE_EPOCH=$$((SOURCE_DATE_EPOCH < 315532800 ? 315532800 : SOURCE_DATE_EPOCH))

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
	dd if=/dev/zero of=$(1) bs=512 count=16384 2>/dev/null
	# mtools uses SOURCE_DATE_EPOCH for mmd and mcopy (without -m),
	# including . and .. entries. Insert files in C locale name order.
	/sbin/mkfs.fat --invariant -i 4c4f5249 -F 16 -s 1 $(1) >/dev/null 2>&1
	$(MTOOLS_ENV) mmd -i $(1) ::EFI
	$(MTOOLS_ENV) mmd -i $(1) ::EFI/BOOT
	$(MTOOLS_ENV) mmd -i $(1) ::boot
	SECURE_BOOT_KEY='$(SECURE_BOOT_KEY)' SECURE_BOOT_CERT='$(SECURE_BOOT_CERT)' tools/prepare-limine-efi.sh $(LIMINE_DIR)/BOOTX64.EFI $(1).conf $(1).BOOTX64.EFI
	SECURE_BOOT_KEY='$(SECURE_BOOT_KEY)' SECURE_BOOT_CERT='$(SECURE_BOOT_CERT)' tools/prepare-limine-efi.sh $(LIMINE_DIR)/BOOTIA32.EFI $(1).conf $(1).BOOTIA32.EFI
	$(MTOOLS_ENV) mcopy -i $(1) $(1).BOOTIA32.EFI ::EFI/BOOT/BOOTIA32.EFI
	$(MTOOLS_ENV) mcopy -i $(1) $(1).BOOTX64.EFI ::EFI/BOOT/BOOTX64.EFI
	rm -f $(1).BOOTX64.EFI $(1).BOOTIA32.EFI
	$(MTOOLS_ENV) mcopy -i $(1) $(1).kernel-slot ::boot/aegis.elf
	$(MTOOLS_ENV) mcopy -i $(1) $(1).kernel-slot ::boot/aegis.old
	rm -f $(1).kernel-slot
	$(MTOOLS_ENV) mcopy -i $(1) $(RECOVERY_ROOTFS) ::boot/recovery.img
	$(MTOOLS_ENV) mcopy -i $(1) $(1).conf ::limine.conf
endef

$(RECOVERY_ROOTFS): user/bin/lorica-recover/lorica-recover.elf tools/build-recovery-rootfs.sh tools/build-env.sh
	bash tools/build-recovery-rootfs.sh $@

# Derive both kernel labels from the selected artifact, not the default pin.
# Re-evaluate on every switch between a local experiment and a release.
build/kernel-identity: $(KERNEL_STRIPPED)
	@umask 022; if test -f build/.kernel-local; then \
	    printf 'local-%.16s\n' "$$(sha256sum $<)" > $@; \
	else cmp KERNEL_VERSION build/.kernel-version && cp build/.kernel-version $@; fi

build/lorica-release build/lorica-release.db &: VERSION build/kernel-identity
	@umask 022; printf 'NAME=LoricaOS\nVERSION=%s\nKERNEL_VERSION=%s\n' '$(AEGIS_OS_VERSION)' "$$(cat build/kernel-identity)" > build/lorica-release
	@umask 022; printf 'loricaos-release\t%s\t\tbuilt-in\n' '$(AEGIS_OS_VERSION)' > build/lorica-release.db

update-package: build/lorica-release
	bash tools/make-update-package.sh

update-test: update-package $(ESP_SERVER) user/bin/herald/herald.elf user/bin/lorica-update/lorica-update.elf build/curl/curl
	bash tools/test-system-update.sh

.PHONY: recovery-corrupt-test
recovery-test recovery-corrupt-test: $(RECOVERY_ROOTFS) $(ESP_SERVER) $(ROOTFS_SERVER)

recovery-test:
	bash tools/test-ext2-repair.sh
	@test "$$(tools/gen-limine-conf.sh server-installed | sed -n 's/^timeout: //p')" = 3
	@tools/gen-limine-conf.sh server-installed | grep -q 'recovery.img'
	bash tools/recovery-boot-test.sh

recovery-corrupt-test:
	bash tools/recovery-boot-test.sh --corrupt

$(ESP_DESKTOP): $(LIMINE_DIR)/BOOTX64.EFI $(LIMINE_DIR)/BOOTIA32.EFI $(LIMINE_BIN) $(KERNEL_STRIPPED) $(RECOVERY_ROOTFS) tools/gen-limine-conf.sh
	$(call ESP_RULE,$@,installed)

$(ESP_SERVER): $(LIMINE_DIR)/BOOTX64.EFI $(LIMINE_DIR)/BOOTIA32.EFI $(LIMINE_BIN) $(KERNEL_STRIPPED) $(RECOVERY_ROOTFS) tools/gen-limine-conf.sh
	$(call ESP_RULE,$@,server-installed)

# The Lumen package supplies the wallpaper PNGs and raw wordmark.

# ── ISO construction (Limine: BIOS + UEFI from one image) ───────────────
# Shared staging + xorriso recipe for all three live ISOs.
#   $(1) = ISO output   $(2) = staging dir   $(3) = gen-limine-conf.sh mode
# $(1)=ISO output  $(2)=staging dir  $(3)=gen-limine live-mode
# $(4)=rootfs image  $(5)=ESP image  $(6)=optional live test resolution
# $(7)=optional fourth module for the local NVIDIA images
define LIMINE_ISO_RULE
	@rm -rf $(2)
	@mkdir -p $(2)/boot/limine $(2)/EFI/BOOT
	cp $(KERNEL_STRIPPED) $(2)/boot/aegis.elf
	cp $(4) $(2)/boot/rootfs.img
	$(if $(filter live server dev,$(3)),python3 tools/build-install-media.py $(4) $(5) $(2)/boot/esp.img,cp $(5) $(2)/boot/esp.img)
	$(if $(IWL_FW),cp $(IWL_FW) $(2)/boot/iwlwifi.ucode,@true)
	$(if $(7),cp "$(7)" $(2)/boot/nvidia.fw)
	KERNEL_HASH=$$(tools/blake2b.sh $(2)/boot/aegis.elf) \
	ROOTFS_HASH=$$(tools/blake2b.sh $(2)/boot/rootfs.img) \
	ESP_HASH=$$(tools/blake2b.sh $(2)/boot/esp.img) \
	FW_HASH=$(if $(IWL_FW),$$(tools/blake2b.sh $(2)/boot/iwlwifi.ucode)) \
	WITH_NVIDIA_FW=$(if $(7),1,0) NVIDIA_FW_HASH=$(if $(7),$$(tools/blake2b.sh $(2)/boot/nvidia.fw)) \
	$(if $(IWL_FW),WITH_FW=1 )sh tools/gen-limine-conf.sh $(3) $(6) > $(2)/boot/limine/limine.conf
	cp $(LIMINE_DIR)/limine-bios.sys $(LIMINE_DIR)/limine-bios-cd.bin $(2)/boot/limine/
	SECURE_BOOT_KEY='$(SECURE_BOOT_KEY)' SECURE_BOOT_CERT='$(SECURE_BOOT_CERT)' tools/prepare-limine-efi.sh $(LIMINE_DIR)/BOOTX64.EFI $(2)/boot/limine/limine.conf $(2)/EFI/BOOT/BOOTX64.EFI
	SECURE_BOOT_KEY='$(SECURE_BOOT_KEY)' SECURE_BOOT_CERT='$(SECURE_BOOT_CERT)' tools/prepare-limine-efi.sh $(LIMINE_DIR)/BOOTIA32.EFI $(2)/boot/limine/limine.conf $(2)/EFI/BOOT/BOOTIA32.EFI
	# Optical x86 boot volume: only the two enrolled (optionally signed)
	# loaders, not Limine's multi-architecture FAT image. Keep the root
	# EFI directory for firmware that reads ISO9660 directly.
	$(MTOOLS_ENV) mformat -C -N 0x4c4f5242 -i $(2)/boot/limine/uefi-boot.img -T 2048 -h 16 -s 63 -c 1 ::
	$(MTOOLS_ENV) mmd -i $(2)/boot/limine/uefi-boot.img ::EFI ::EFI/BOOT
	$(MTOOLS_ENV) mcopy -i $(2)/boot/limine/uefi-boot.img $(2)/EFI/BOOT/BOOTIA32.EFI $(2)/EFI/BOOT/BOOTX64.EFI ::EFI/BOOT/
	# Explicit ISO paths (highest weight first) keep LBA order independent
	# of the host directory iteration order. Keep the list outside the ISO.
	find $(2) -type f -printf '/%P\n' | sort | awk '{print 1000-NR, $$0}' > $(2).weights
	# xorriso treats a zero file date as "keep the source timestamps".
	stamp=$$(date -u -d "@$$((SOURCE_DATE_EPOCH ? SOURCE_DATE_EPOCH : 1))" +%Y%m%d%H%M%S00) && \
	xorriso -as mkisofs -R -r -J -V ISOIMAGE \
	    --modification-date="$$stamp" --set_all_file_dates "$$stamp" \
	    --sort-weight-list $(2).weights \
	    -b boot/limine/limine-bios-cd.bin \
	    -no-emul-boot -boot-load-size 4 -boot-info-table \
	    --efi-boot boot/limine/uefi-boot.img \
	    -efi-boot-part --efi-boot-image \
	    --protective-msdos-label \
	    $(2) -o $(1)
	$(LIMINE_BIN) bios-install $(1)
endef

# ── The two production ISOs ─────────────────────────────────────────────────
$(BUILD)/loricaos-desktop.iso: $(KERNEL_STRIPPED) $(ROOTFS_DESKTOP) $(ESP_DESKTOP) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh tools/build-install-media.py
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/desktop-isodir,live,$(ROOTFS_DESKTOP),$(ESP_DESKTOP))

$(BUILD)/loricaos-server.iso: $(KERNEL_STRIPPED) $(ROOTFS_SERVER) $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh tools/build-install-media.py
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
$(BUILD)/loricaos-desktop-dev.iso: $(KERNEL_STRIPPED) $(ROOTFS_DESKTOP) $(ESP_DESKTOP) $(LIMINE_BIN) tools/gen-limine-conf.sh tools/build-install-media.py
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/desktop-dev-isodir,dev,$(ROOTFS_DESKTOP),$(ESP_DESKTOP))

desktop-dev-iso: $(BUILD)/loricaos-desktop-dev.iso

# Local live desktop with a page-padded firmware bundle. A separate staging
# directory keeps it out of the normal desktop, installer and recovery images.
# Recheck on each build so switching to an older input cannot reuse an ISO.
.PHONY: desktop-nvidia-iso check-nvidia-fw
desktop-nvidia-iso: $(BUILD)/loricaos-desktop-nvidia.iso
check-nvidia-fw:
	@test -n "$(strip $(IWL_FW))" || { echo 'The NVIDIA desktop requires IWL_FW as module 3' >&2; exit 1; }
	@case "$${NVIDIA_FW:-}" in /*) ;; *) echo 'Set NVIDIA_FW=/absolute/path/payload.fw' >&2; exit 1;; esac
	@test -f "$$NVIDIA_FW" && test -s "$$NVIDIA_FW" && test $$(( $$(wc -c < "$$NVIDIA_FW") % 4096 )) -eq 0 || \
	    { echo 'NVIDIA_FW must name a nonempty bundle padded to whole 4096-byte pages' >&2; exit 1; }

$(BUILD)/loricaos-desktop-nvidia.iso: check-nvidia-fw $(KERNEL_STRIPPED) $(ROOTFS_DESKTOP) $(ESP_DESKTOP) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh tools/build-install-media.py
	@test -s "$(IWL_FW)" || { echo 'The third boot module must contain Wi-Fi firmware' >&2; exit 1; }
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/desktop-nvidia-isodir,live,$(ROOTFS_DESKTOP),$(ESP_DESKTOP),,$$NVIDIA_FW)

# Test media have private roots. Never depend on a test payload for a normal
# boot, or reuse an image whose contents depend on the previous make goal.
$(BUILD)/loricaos-test.iso: $(KERNEL_STRIPPED) $(BUILD)/rootfs-selftest.img $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/selftest-isodir,selftest,$(BUILD)/rootfs-selftest.img,$(ESP_SERVER))
selftest-iso: $(BUILD)/loricaos-test.iso

.PHONY: compute-iso
compute-iso: $(BUILD)/loricaos-compute.iso
$(BUILD)/loricaos-compute.iso: $(KERNEL_STRIPPED) $(BUILD)/rootfs-compute.img $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/compute-isodir,compute,$(BUILD)/rootfs-compute.img,$(ESP_SERVER))

# Private test media only. Keep input weights and generated scores out of git.
.PHONY: transformer-iso transformer-nvidia-iso transformer-capacity-iso check-stories-model
.PHONY: transformer-chat-iso transformer-context-iso transformer-context-cpu-iso transformer-latency-iso
transformer-context-cpu-iso: $(BUILD)/loricaos-transformer-context-cpu.iso
$(BUILD)/loricaos-transformer-context-cpu.iso: $(KERNEL_STRIPPED) $(BUILD)/rootfs-transformer-context-cpu.img $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/transformer-context-cpu-isodir,transformer,$(BUILD)/rootfs-transformer-context-cpu.img,$(ESP_SERVER))

transformer-context-iso: $(BUILD)/loricaos-transformer-context.iso
$(BUILD)/loricaos-transformer-context.iso: check-nvidia-fw $(KERNEL_STRIPPED) $(BUILD)/rootfs-transformer-context.img $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/transformer-context-isodir,transformer-nvidia,$(BUILD)/rootfs-transformer-context.img,$(ESP_SERVER),,$$NVIDIA_FW)

transformer-latency-iso: $(BUILD)/loricaos-transformer-latency.iso
$(BUILD)/loricaos-transformer-latency.iso: check-nvidia-fw $(KERNEL_STRIPPED) $(BUILD)/rootfs-transformer-latency.img $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/transformer-latency-isodir,transformer-nvidia,$(BUILD)/rootfs-transformer-latency.img,$(ESP_SERVER),,$$NVIDIA_FW)

transformer-chat-iso: $(BUILD)/loricaos-transformer-chat.iso
$(BUILD)/loricaos-transformer-chat.iso: check-nvidia-fw $(KERNEL_STRIPPED) $(BUILD)/rootfs-transformer-chat.img $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/transformer-chat-isodir,transformer-nvidia,$(BUILD)/rootfs-transformer-chat.img,$(ESP_SERVER),,$$NVIDIA_FW)

transformer-nvidia-iso: $(BUILD)/loricaos-transformer-nvidia.iso
$(BUILD)/loricaos-transformer-nvidia.iso: check-nvidia-fw $(KERNEL_STRIPPED) $(BUILD)/rootfs-transformer-nvidia.img $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/transformer-nvidia-isodir,transformer-nvidia,$(BUILD)/rootfs-transformer-nvidia.img,$(ESP_SERVER),,$$NVIDIA_FW)

# Reuse the GPU test boot command, but keep the capacity fixture and its
# filesystem independent of the model, reference logits and generation test.
transformer-capacity-iso: $(BUILD)/loricaos-transformer-capacity.iso
$(BUILD)/loricaos-transformer-capacity.iso: check-nvidia-fw $(KERNEL_STRIPPED) $(BUILD)/rootfs-transformer-capacity.img $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/transformer-capacity-isodir,transformer-nvidia,$(BUILD)/rootfs-transformer-capacity.img,$(ESP_SERVER),,$$NVIDIA_FW)

transformer-iso: $(BUILD)/loricaos-transformer.iso
$(BUILD)/loricaos-transformer.iso: $(KERNEL_STRIPPED) $(BUILD)/rootfs-transformer.img $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/transformer-isodir,transformer,$(BUILD)/rootfs-transformer.img,$(ESP_SERVER))

check-stories-model:
	@test -f "$(STORIES_GGUF)" || { echo 'Set STORIES_GGUF to a supported local Stories or Qwen2.5 GGUF file' >&2; exit 1; }

$(BUILD)/transformer/model.gguf: check-stories-model
	@mkdir -p $(@D)
	@cmp -s "$(STORIES_GGUF)" $@ || cp "$(STORIES_GGUF)" $@

$(BUILD)/transformer/first.f32 $(BUILD)/transformer/second.f32: $(BUILD)/transformer/model.gguf tools/transformer/reference.py tools/transformer/k_reference.py tools/transformer/qwen_reference.py
	@set -e; tmp=$$(mktemp -d "$(@D)/ref.XXXXXX"); trap 'rm -rf "$$tmp"' EXIT; \
	python3 tools/transformer/reference.py $< --fixture $(basename $(@F)) --steps 8 --logits "$$tmp/ref.f32"; \
	mv "$$tmp/ref.f32" $@

# Console for interactive stress, benchmark and migration tests.
.PHONY: diagnostics-iso
diagnostics-iso: $(BUILD)/loricaos-diagnostics.iso
$(BUILD)/loricaos-diagnostics.iso: $(KERNEL_STRIPPED) $(BUILD)/rootfs-diagnostics.img $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/diagnostics-isodir,test,$(BUILD)/rootfs-diagnostics.img,$(ESP_SERVER))

$(BUILD)/loricaos-ffsmoke.iso: $(KERNEL_STRIPPED) $(BUILD)/rootfs-ffsmoke.img $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/ffsmoke-isodir,ffsmoke,$(BUILD)/rootfs-ffsmoke.img,$(ESP_SERVER))
ffsmoke-iso: $(BUILD)/loricaos-ffsmoke.iso

# Graphical stability soak ISO: desktop image, kernel cmdline `stresssoak` +
# boot=graphical, so vigil auto-runs /bin/stresstest inside a real graphical
# session. Auto-boots (timeout 0). Not a release artifact — a soak harness.
SOAK_SECONDS ?= 600
$(BUILD)/loricaos-soak.iso: private export SOAK_SECONDS := $(SOAK_SECONDS)
$(BUILD)/loricaos-soak.iso: $(KERNEL_STRIPPED) $(BUILD)/rootfs-soak-desktop.img $(ESP_DESKTOP) $(IWL_FW) $(LIMINE_BIN) tools/gen-limine-conf.sh
	$(call LIMINE_ISO_RULE,$@,$(BUILD)/soak-isodir,soak,$(BUILD)/rootfs-soak-desktop.img,$(ESP_DESKTOP))
soak-iso: $(BUILD)/loricaos-soak.iso
.PHONY: soak-test
soak-test: soak-iso
	python3 -B tools/test-soak.py "$(BUILD)/loricaos-soak.iso" "$(BUILD)/soak-$(SOAK_SECONDS)" --seconds "$(SOAK_SECONDS)"

# Manifest + skeleton sources, per layer. A rootfs rebuilds when any binary it
# packs OR any skeleton file (cap policies, vigil services, /etc) changes.
manifest_sources = $(shell awk '!/^[[:space:]]*\#/ && NF>=2 && $$3=="$(1)" {print $$1}' rootfs.manifest 2>/dev/null)
MANIFEST_SRCS_BASE    := $(call manifest_sources,)
SKELETON_FILES_BASE    := $(shell find rootfs         -type f 2>/dev/null)
# rootfs-desktop/ holds the gui-installer bundle skeleton and fallback artwork;
# the rest of the graphical stack is fetched as packages. The desktop
# rootfs is assembled, not built from a manifest, so there is no desktop manifest.
SKELETON_FILES_DESKTOP := $(shell find rootfs-desktop -type f 2>/dev/null)

# Coreutils are a fetched artifact (LoricaOS/coreutils), not built in-tree. The
# fetch unpacks coreutils.hpkg's /bin payload into vendor/coreutils/bin/; the
# rootfs.manifest entries point there, so MANIFEST_SRCS_BASE lists those files as
# prereqs and this pattern rule satisfies them from the fetch stamp.
vendor/coreutils/.fetched: COREUTILS_VERSION tools/coreutils.sha256 tools/fetch-coreutils.sh
	bash tools/fetch-coreutils.sh
vendor/coreutils/bin/%: vendor/coreutils/.fetched
	@test -f '$@' || { echo "coreutils: $@ missing from fetched package" >&2; exit 1; }

# Only the media smoke image requires this test clip.
build/ffsmoke-media/clip.mp4:
	@echo 'Provide a nonempty H.264/AAC clip at $@ or run make ffsmoke-test' >&2; exit 1

ROOTFS_INPUTS := rootfs.manifest tools/build-env.sh tools/build-rootfs.sh $(MANIFEST_SRCS_BASE) $(SKELETON_FILES_BASE)
$(ROOTFS_SERVER): $(ROOTFS_INPUTS)
	AEGIS_PROFILE=server bash tools/build-rootfs.sh $@

define TEST_ROOT
$(BUILD)/rootfs-$(1).img: $$(ROOTFS_INPUTS) $(call manifest_sources,$(1))
	AEGIS_PROFILE=server bash tools/build-rootfs.sh $$@ --tests $(1)
endef
$(BUILD)/rootfs-transformer-context-cpu.img: $(ROOTFS_INPUTS) $(call manifest_sources,transformer) user/bin/story/storycontext-cpu.elf
	AEGIS_PROFILE=server bash tools/build-rootfs.sh $@ --tests transformer-context-cpu

$(BUILD)/rootfs-transformer-context.img: $(ROOTFS_INPUTS) $(call manifest_sources,transformer) user/bin/story/storycontext.elf tools/transformer/gpu.policy
	AEGIS_PROFILE=server bash tools/build-rootfs.sh $@ --tests transformer-context

$(BUILD)/rootfs-transformer-latency.img: $(ROOTFS_INPUTS) $(call manifest_sources,transformer) user/bin/story/storylatency.elf tools/transformer/gpu.policy
	AEGIS_PROFILE=server bash tools/build-rootfs.sh $@ --tests transformer-latency

$(BUILD)/rootfs-transformer-chat.img: $(ROOTFS_INPUTS) $(call manifest_sources,transformer) $(call manifest_sources,transformer-chat) user/bin/story/storychat.elf
	AEGIS_PROFILE=server bash tools/build-rootfs.sh $@ --tests transformer-chat

$(BUILD)/rootfs-transformer-nvidia.img: $(ROOTFS_INPUTS) $(call manifest_sources,transformer) user/bin/story/storytest-gpu.elf tools/transformer/gpu.policy
	AEGIS_PROFILE=server bash tools/build-rootfs.sh $@ --tests transformer-nvidia

$(BUILD)/rootfs-transformer-capacity.img: $(ROOTFS_INPUTS) user/bin/story/storycapacity.elf tools/transformer/gpu.policy
	AEGIS_PROFILE=server bash tools/build-rootfs.sh $@ --tests transformer-capacity

TEST_SUITES := selftest compute transformer ffsmoke soak diagnostics
$(foreach suite,$(TEST_SUITES),$(eval $(call TEST_ROOT,$(suite))))

# The desktop rootfs is ASSEMBLED from fetched component packages (the released
# .hpkgs of the per-component LoricaOS repos), not compiled from in-tree graphical
# source. fetch-components downloads + unpacks them into an overlay + emits the
# herald db; make-desktop-meta adds the `desktop` meta-package; assemble layers
# the overlay + the in-tree gui-installer + the db onto the server base.
DESKTOP_FONTS := assets/LoricaSans-Regular.ttf assets/LoricaMono-Regular.ttf
$(BUILD)/desktop-overlay.db: VERSION GLYPH_VERSION user/lib/glyph/lumen_proto.h tools/components.list tools/desktop_packages.py tools/fetch-components.sh tools/make-desktop-meta.sh tools/build-env.sh $(DESKTOP_FONTS)
	bash tools/fetch-components.sh
	bash tools/make-desktop-meta.sh

# The desktop rootfs bakes /etc/aegis/autologin=live so the LIVE ISO boots
# straight to the desktop (no greeter friction on a "try it" boot). This is the
# one sanctioned default: the install template excludes it. See docs/autologin.md.
DESKTOP_TOOLS := user/bin/gui-installer/gui-installer.elf user/bin/disk-utility/disk-utility.elf \
                 user/bin/ipconfig/ipconfig.elf user/bin/startup-chime/startup-chime.elf
DESKTOP_INPUTS := $(BUILD)/desktop-overlay.db $(DESKTOP_TOOLS) $(SKELETON_FILES_DESKTOP) tools/assemble-desktop-rootfs.sh tools/catalog-extras.list
$(ROOTFS_DESKTOP): $(ROOTFS_SERVER) $(DESKTOP_INPUTS)
	AUTOLOGIN=live bash tools/assemble-desktop-rootfs.sh $@

$(BUILD)/rootfs-soak-desktop.img: $(BUILD)/rootfs-soak.img $(DESKTOP_INPUTS)
	AUTOLOGIN=live bash tools/assemble-desktop-rootfs.sh $@ --soak

rootfs: $(ROOTFS_DESKTOP) $(ROOTFS_SERVER)

# ── Tests ───────────────────────────────────────────────────────────────────
# (1) boot the live ISO → GUI greeter ("[BASTION] greeter ready") = kernel +
#     userland + display stack all up.
# (2) boot the selftest ISO → "[CAPTEST] ALL PASS" = userland capability model
#     enforced (every privileged op denied to a baseline process).
# (1) desktop ISO  -> GUI greeter ("[BASTION] greeter ready").
# (2) server  ISO  -> text console login ("[SERVERTEST] ...") + NO graphical
#     binaries present.
# (3) selftest ISO -> "[CAPTEST] ALL PASS" (userland capability model).
test: desktop-iso server-iso $(BUILD)/loricaos-test.iso
	bash tools/ostest.sh $(BUILD)/loricaos-desktop.iso
	bash tools/servertest.sh $(BUILD)/loricaos-server.iso
	bash tools/selftest.sh $(BUILD)/loricaos-test.iso

# Exercise client actions and the desktop workflow on fresh diskless boots.
.PHONY: desktop-test
desktop-test: desktop-iso
	python3 -B tools/test-desktop.py $(BUILD)/loricaos-desktop.iso --launcher --windows
	python3 -B tools/test-afterglow.py $(BUILD)/loricaos-desktop.iso
	python3 -B tools/test-workspace.py $(BUILD)/loricaos-desktop.iso

# Qualify existing artifacts, not a fresh rebuild that might change the
# kernel or component inputs. Keep the slow encrypted guests out of `test`.
LIFECYCLE_SERVER ?= $(BUILD)/loricaos-server.iso
LIFECYCLE_DESKTOP ?= $(BUILD)/loricaos-desktop.iso

# Use a matching development pair. These exercise the session policies,
# not the versions of Bastion and Lumen in the published component lock.
.PHONY: session-test
session-test:
	python3 -B tools/test-console-logins.py "$(LIFECYCLE_SERVER)"
	python3 -B tools/test-console-logins.py "$(LIFECYCLE_SERVER)" --failed-command
	python3 -B tools/session_accounts.py "$(LIFECYCLE_SERVER)" --jobs $(OVMF_ARGS)
	python3 -B tools/test-desktop-accounts.py "$(LIFECYCLE_DESKTOP)" --live-turnover
	python3 -B tools/test-desktop-accounts.py "$(LIFECYCLE_DESKTOP)" --jobs $(OVMF_ARGS)
	python3 -B tools/test-draft-recovery.py "$(LIFECYCLE_DESKTOP)" $(OVMF_ARGS)

# Additional checks require Aegis login scopes; keep session-test runnable
# against the preserved Wave 3 pair. Only disposable disks are used.
.PHONY: login-scope-test
login-scope-test:
	python3 -B tools/test-session-lifetime.py "$(LIFECYCLE_SERVER)" --console
	python3 -B tools/test-session-lifetime.py "$(LIFECYCLE_DESKTOP)" --unfinished
	python3 -B tools/test-session-lifetime.py "$(LIFECYCLE_DESKTOP)" --foreground
	python3 -B tools/test-session-lifetime.py "$(LIFECYCLE_DESKTOP)"
	python3 -B tools/test-desktop-accounts.py "$(LIFECYCLE_DESKTOP)" --jobs --scopes $(OVMF_ARGS)

# Recovery and endurance use existing media, never a release build. Keep
# fault injection off the development pair and out of the installer.
SESSION_PROBES ?= build/session-probes
.PHONY: desktop-recovery-test session-endurance-test
desktop-recovery-test:
	@cmp "$(LIFECYCLE_DESKTOP)" "$(SESSION_PROBES)/desktop.iso" || { echo "Rebuild probes for this desktop ISO" >&2; exit 1; }
	cd "$(SESSION_PROBES)" && sha256sum -c SHA256SUMS
	python3 -B tools/test-desktop-recovery.py "$(SESSION_PROBES)/lumen.iso" $(SESSION_CAPTURES)
	python3 -B tools/test-panel-recovery.py "$(SESSION_PROBES)/lumen-shell.iso" --startup lumen-shell $(SESSION_CAPTURES)
	python3 -B tools/test-panel-recovery.py "$(SESSION_PROBES)/citadel-dock.iso" --startup citadel-dock $(SESSION_CAPTURES)
	python3 -B tools/test-panel-recovery.py "$(LIFECYCLE_DESKTOP)" $(SESSION_CAPTURES)

SESSION_COUNT ?= 3
session-endurance-test:
	python3 -B tools/test-session-endurance.py "$(LIFECYCLE_DESKTOP)" --sessions "$(SESSION_COUNT)" $(OVMF_ARGS) $(SESSION_CAPTURES)

.PHONY: power-test power-retry-test session-metrics-test update-compat-test update-interrupt-test
.PHONY: app-actions-test app-capacity-test draft-publication-test
power-test:
	python3 -B tools/test-power.py "$(LIFECYCLE_SERVER)" $(OVMF_ARGS) $(if $(POWER_CAPTURES),--captures "$(POWER_CAPTURES)/console")
	python3 -B tools/test-power.py "$(LIFECYCLE_DESKTOP)" --desktop $(OVMF_ARGS) $(if $(POWER_CAPTURES),--captures "$(POWER_CAPTURES)/desktop")

power-retry-test:
	cmp "$(LIFECYCLE_DESKTOP)" "$(SESSION_PROBES)/desktop.iso"
	cd "$(SESSION_PROBES)" && grep -Eq '^[0-9a-f]{64}  power\.iso$$' SHA256SUMS && sha256sum -c SHA256SUMS
	python3 -B tools/test-power.py "$(SESSION_PROBES)/power.iso" --retry-probe $(if $(POWER_CAPTURES),--captures "$(POWER_CAPTURES)/retry")

session-metrics-test: SESSION_COUNT = 6
session-metrics-test:
	python3 -B tools/test-session-endurance.py "$(LIFECYCLE_DESKTOP)" --metrics --sessions "$(SESSION_COUNT)" $(OVMF_ARGS) $(SESSION_CAPTURES)

update-compat-test: export MAKE := $(MAKE)
update-compat-test:
	@test -f "$(OTHER_KERNEL)" || { echo 'Set OTHER_KERNEL to a different local x86-64 test ELF' >&2; exit 1; }
	python3 -B tools/test-update-compat.py "$(LIFECYCLE_SERVER)" --other-kernel "$(OTHER_KERNEL)" $(OVMF_ARGS) $(SESSION_CAPTURES)

update-interrupt-test: export MAKE := $(MAKE)
update-interrupt-test:
	python3 -B tools/test-update-interrupt.py "$(LIFECYCLE_SERVER)" $(OVMF_ARGS) $(SESSION_CAPTURES)

app-capacity-test: ACTION_MODE = --capacity
app-actions-test app-capacity-test:
	cmp "$(LIFECYCLE_DESKTOP)" "$(SESSION_PROBES)/desktop.iso"
	cd "$(SESSION_PROBES)" && grep -Eq '^[0-9a-f]{64}  actions\.iso$$' SHA256SUMS && sha256sum -c SHA256SUMS
	python3 -B tools/test-app-actions.py "$(SESSION_PROBES)/actions.iso" $(ACTION_MODE) $(SESSION_CAPTURES)

draft-publication-test: export MAKE := $(MAKE)
draft-publication-test:
	@test -n "$(DRAFT_APPS)" && test -n "$(DRAFT_SDK)" || { echo 'Set DRAFT_APPS and DRAFT_SDK to the matching sources and SDK' >&2; exit 1; }
	python3 -B tools/test-draft-publication.py "$(LIFECYCLE_DESKTOP)" --apps "$(DRAFT_APPS)" --sdk "$(DRAFT_SDK)" $(OVMF_ARGS) $(SESSION_CAPTURES)

# Explicit local builder only. Read the kernel and firmware from the same
# development ISO as the root; never run fetch-kernel or update a release.
.PHONY: session-probe-media
session-probe-media: private override KERNEL_STRIPPED = build/session-probes/work/aegis.elf
session-probe-media: private override IWL_FW = build/session-probes/work/iwlwifi.ucode
session-probe-media: private override SECURE_BOOT_KEY =
session-probe-media: private override SECURE_BOOT_CERT =
session-probe-media: export PROBE_MAKE := $(MAKE)
session-probe-media:
	@test -x build/limine || { echo 'Need the existing Limine tools from an x86 build' >&2; exit 1; }
	python3 -B tools/build-session-probes.py "$(LIFECYCLE_DESKTOP)" "$(LUMEN_SRC)" "$(SHELL_SRC)" "$(DOCK_SRC)"
	$(call SESSION_PROBE_RULE,lumen)
	$(call SESSION_PROBE_RULE,lumen-shell)
	$(call SESSION_PROBE_RULE,citadel-dock)
	$(call SESSION_PROBE_RULE,power)
	$(call SESSION_PROBE_RULE,actions)
	cd build/session-probes/work && sha256sum desktop.iso lumen.iso lumen-shell.iso citadel-dock.iso power.iso actions.iso > SHA256SUMS && \
	    mv desktop.iso lumen.iso lumen-shell.iso citadel-dock.iso power.iso actions.iso .. && mv SHA256SUMS ..

define SESSION_PROBE_RULE
	$(call LIMINE_ISO_RULE,build/session-probes/work/$(1).iso,build/session-probes/work/stage,session-probe,build/session-probes/work/$(1).img,build/session-probes/work/esp.img)
endef

.PHONY: lifecycle-test
lifecycle-test:
	python3 tools/test-installer.py "$(LIFECYCLE_SERVER)" --lifecycle --nvme4k $(OVMF_ARGS)
	python3 tools/test-installer.py "$(LIFECYCLE_SERVER)" --lifecycle --encrypted $(OVMF_ARGS)
	python3 tools/test-installer.py "$(LIFECYCLE_DESKTOP)" --lifecycle --desktop $(OVMF_ARGS)
	python3 tools/test-installer.py "$(LIFECYCLE_DESKTOP)" --lifecycle --desktop --encrypted $(OVMF_ARGS)

# Full-cohort rehearsal uses the same assembly and live defaults as distribution,
# but never writes release pins, the vendor cache or the release overlay.
.PHONY: desktop-rehearsal check-rehearsal-input
desktop-rehearsal: export REHEARSAL_PACKAGES := $(REHEARSAL_PACKAGES)
check-rehearsal-input:
	@test -d "$$REHEARSAL_PACKAGES" || { echo 'Set REHEARSAL_PACKAGES to a complete x86 image package directory' >&2; exit 2; }
	@test -z "$${LOCAL_KERNEL+x}$${LOCAL_KERNEL_SHA256+x}" || { echo 'Rehearsal requires a published kernel' >&2; exit 2; }

desktop-rehearsal: check-rehearsal-input $(ROOTFS_SERVER) $(ESP_DESKTOP) $(IWL_FW) $(LIMINE_BIN) $(DESKTOP_TOOLS) build/lorica-release.db
	python3 tools/desktop_packages.py rehearse "$$REHEARSAL_PACKAGES"
	cat build/lorica-release.db >> build/desktop-rehearsal/desktop-overlay.db
	AUTOLOGIN=live bash tools/assemble-desktop-rootfs.sh build/desktop-rehearsal/rootfs.img --rehearsal
	$(call LIMINE_ISO_RULE,build/desktop-rehearsal/desktop.iso,build/desktop-rehearsal/isodir,live,build/desktop-rehearsal/rootfs.img,$(ESP_DESKTOP))

# Native development preview. Consume the SDK and applications from a single
# image build and put both the overlay and the ISO under a private prefix.
.PHONY: creator-iso
CREATOR_PACKAGES ?= $(CURDIR)/build/creator/packages
CREATOR_CC ?= $(MUSL_GCC)
CREATOR_SYSROOT ?= $(CURDIR)/build/musl-dynamic/usr
creator-iso: $(ROOTFS_SERVER) $(ESP_DESKTOP) $(IWL_FW) $(LIMINE_BIN) $(DESKTOP_TOOLS) build/lorica-release.db
	python3 tools/desktop_packages.py creator "$(CREATOR_PACKAGES)"
	cat build/lorica-release.db >> build/creator/desktop-overlay.db
	CC="$(CREATOR_CC)" SYSROOT="$(CREATOR_SYSROOT)" MAKE="$(MAKE)" bash tools/assemble-creator.sh "$(CREATOR_PACKAGES)"
	AUTOLOGIN=live bash tools/assemble-desktop-rootfs.sh build/creator/rootfs.img --creator
	$(call LIMINE_ISO_RULE,build/creator/desktop.iso,build/creator/isodir,live,build/creator/rootfs.img,$(ESP_DESKTOP))

# Local comparison images never feed release targets. Keep the normal
# server base, firmware, ESP and installer; substitute only selected packages.
# Do not sign or record a distribution desktop meta-package for this set.
.PHONY: desktop-candidate check-candidate-input
desktop-candidate: export CANDIDATE_PACKAGES := $(CANDIDATE_PACKAGES)
check-candidate-input:
	@test -n "$$CANDIDATE_PACKAGES" && test -d "$$CANDIDATE_PACKAGES" || \
	    { echo 'Specify CANDIDATE_PACKAGES=<directory of local .hpkg builds>' >&2; exit 2; }

desktop-candidate: check-candidate-input $(ROOTFS_SERVER) $(ESP_DESKTOP) $(IWL_FW) $(LIMINE_BIN) $(DESKTOP_TOOLS) build/lorica-release.db
	bash tools/fetch-components.sh --candidate "$$CANDIDATE_PACKAGES"
	cat build/lorica-release.db >> build/desktop-candidate/desktop-overlay.db
	AUTOLOGIN=live bash tools/assemble-desktop-rootfs.sh build/desktop-candidate/rootfs.img --candidate
	$(call LIMINE_ISO_RULE,build/desktop-candidate/desktop.iso,build/desktop-candidate/isodir,live,build/desktop-candidate/rootfs.img,$(ESP_DESKTOP))
	cd build/desktop-candidate && sha256sum desktop.iso desktop-overlay.db rootfs.img > SHA256SUMS
	@cat build/desktop-candidate/SHA256SUMS

# Keep theme and resolution fixtures out of the regular candidate and ESP.
# The normal 1280x800 image intentionally keeps the firmware's default.
.PHONY: design-test-media
design-test-media: desktop-candidate
	mkdir -p build/design-test
	AUTOLOGIN=live bash tools/assemble-desktop-rootfs.sh build/design-test/light.img --candidate-light
	cp build/desktop-candidate/desktop.iso build/design-test/dark-1280x800.iso
	$(call LIMINE_ISO_RULE,build/design-test/light-1280x800.iso,build/design-test/stage,live,build/design-test/light.img,$(ESP_DESKTOP))
	$(call LIMINE_ISO_RULE,build/design-test/dark-800x600.iso,build/design-test/stage,live,build/desktop-candidate/rootfs.img,$(ESP_DESKTOP),800x600)
	$(call LIMINE_ISO_RULE,build/design-test/light-800x600.iso,build/design-test/stage,live,build/design-test/light.img,$(ESP_DESKTOP),800x600)
	$(call LIMINE_ISO_RULE,build/design-test/dark-1920x1080.iso,build/design-test/stage,live,build/desktop-candidate/rootfs.img,$(ESP_DESKTOP),1920x1080)
	$(call LIMINE_ISO_RULE,build/design-test/light-1920x1080.iso,build/design-test/stage,live,build/design-test/light.img,$(ESP_DESKTOP),1920x1080)

# Same candidate desktop, separate diskless test boot. Never inject the
# probe flag into the preview or release image.
.PHONY: desktop-probe
desktop-probe: desktop-candidate
	$(call LIMINE_ISO_RULE,build/desktop-candidate/probe.iso,build/desktop-candidate/probedir,desktop-probe,build/desktop-candidate/rootfs.img,$(ESP_DESKTOP))
	python3 tools/test-desktop.py build/desktop-candidate/probe.iso --probe --windows

# Boot through the real greeter, unlike the autologin client-test media.
# Use the isolated candidate overlay; never edit the production account
# files, default live ISO or installed boot configuration for these tests.
.PHONY: session-test-media
session-test-media: desktop-candidate
	mkdir -p build/session-test
	AUTOLOGIN= bash tools/assemble-desktop-rootfs.sh build/session-test/dark.img --candidate
	AUTOLOGIN= bash tools/assemble-desktop-rootfs.sh build/session-test/light.img --candidate-light
	$(call LIMINE_ISO_RULE,build/session-test/dark-1280x800.iso,build/session-test/stage,live,build/session-test/dark.img,$(ESP_DESKTOP))
	$(call LIMINE_ISO_RULE,build/session-test/light-1280x800.iso,build/session-test/stage,live,build/session-test/light.img,$(ESP_DESKTOP))
	$(call LIMINE_ISO_RULE,build/session-test/dark-800x600.iso,build/session-test/stage,live,build/session-test/dark.img,$(ESP_DESKTOP),800x600)
	$(call LIMINE_ISO_RULE,build/session-test/light-800x600.iso,build/session-test/stage,live,build/session-test/light.img,$(ESP_DESKTOP),800x600)
	$(call LIMINE_ISO_RULE,build/session-test/dark-1920x1080.iso,build/session-test/stage,live,build/session-test/dark.img,$(ESP_DESKTOP),1920x1080)
	$(call LIMINE_ISO_RULE,build/session-test/light-1920x1080.iso,build/session-test/stage,live,build/session-test/light.img,$(ESP_DESKTOP),1920x1080)

# Optional larger fixtures: one boot override, no change to installed modes.
SCALE_TESTS := $(addprefix scaling-test-,1600x900 1920x1200 2560x1440)
.PHONY: scaling-test $(SCALE_TESTS)
scaling-test: $(SCALE_TESTS)
$(SCALE_TESTS): scaling-test-%: session-test-media
	$(call LIMINE_ISO_RULE,build/session-test/dark-$*.iso,build/session-test/stage-$*,live,build/session-test/dark.img,$(ESP_DESKTOP),$*)
	python3 -B tools/test-design.py build/session-test/dark-$*.iso --size $* --session --glass --captures build/session-test/design-$*
	python3 -B tools/test-settings.py build/session-test/dark-$*.iso --size $* --captures build/session-test/settings-$*

# A private, offline test image, never an input to the normal ISO rules.
.PHONY: catalog-test-media
catalog-test-media: export CATALOG_PACKAGES := $(CATALOG_PACKAGES)
catalog-test-media: $(ROOTFS_SERVER) $(ESP_SERVER) $(IWL_FW) $(LIMINE_BIN)
	bash tools/build-catalog-fixture.sh
	$(call LIMINE_ISO_RULE,build/catalog-test/server.iso,build/catalog-test/isodir,server,build/catalog-test/server.img,$(ESP_SERVER))

# Disposable manual-login guests only. Neither fixture is a release input.
.PHONY: catalog-desktop-base catalog-media-test catalog-optional-test
catalog-desktop-base: desktop-candidate
	mkdir -p build/catalog-test
	AUTOLOGIN= bash tools/assemble-desktop-rootfs.sh build/catalog-test/base.img --candidate

catalog-media-test: catalog-desktop-base
	bash tools/build-media-fixture.sh
	$(call LIMINE_ISO_RULE,build/catalog-test/media.iso,build/catalog-test/media-stage,live,build/catalog-test/media.img,$(ESP_DESKTOP))

catalog-optional-test: export CATALOG_PACKAGES := $(CATALOG_PACKAGES)
catalog-optional-test: catalog-desktop-base
	bash tools/build-catalog-fixture.sh optional
	$(call LIMINE_ISO_RULE,build/catalog-test/optional.iso,build/catalog-test/optional-stage,live,build/catalog-test/optional.img,$(ESP_DESKTOP))

.PHONY: sdk-test-media
sdk-test-media: export CATALOG_PACKAGES := $(SDK_PACKAGE_DIR)
sdk-test-media: catalog-desktop-base
	bash tools/build-catalog-fixture.sh sdk
	$(call LIMINE_ISO_RULE,build/catalog-test/sdk.iso,build/catalog-test/sdk-stage,live,build/catalog-test/sdk.img,$(ESP_DESKTOP))

# FFmpeg-port smoke: build the ffmpeg statics if needed, fetch a real H.264
# mp4, boot the ffsmoke ISO, expect "[FFSMOKE] PASS" (demux + threaded H.264
# decode + swscale on Aegis). Needs network for the one-time media fetch.
ffsmoke-test:
	bash tools/ffsmoke-test.sh

version:
	@echo "LoricaOS $(AEGIS_OS_VERSION)$(if $(wildcard PRERELEASE),-$(file <PRERELEASE)) (kernel $(KERNEL_VERSION))"

clean:
	$(MAKE) -C user/lib/compute clean
	$(MAKE) -C user/bin/computetest clean
	$(MAKE) -C user/lib/transformer clean
	$(MAKE) -C user/bin/story clean
	rm -rf $(BUILD)/loricaos-transformer-capacity.iso $(BUILD)/transformer-capacity-isodir $(BUILD)/rootfs-transformer-capacity.img
	rm -rf $(BUILD)/loricaos-transformer-context-cpu.iso $(BUILD)/transformer-context-cpu-isodir $(BUILD)/rootfs-transformer-context-cpu.img
	rm -rf $(BUILD)/loricaos-transformer-context.iso $(BUILD)/transformer-context-isodir $(BUILD)/rootfs-transformer-context.img
	rm -rf $(BUILD)/loricaos-transformer-latency.iso $(BUILD)/transformer-latency-isodir $(BUILD)/rootfs-transformer-latency.img
	rm -rf $(BUILD)/loricaos-transformer-chat.iso $(BUILD)/transformer-chat-isodir $(BUILD)/rootfs-transformer-chat.img
	rm -rf $(BUILD)/loricaos-transformer-nvidia.iso $(BUILD)/transformer-nvidia-isodir $(BUILD)/rootfs-transformer-nvidia.img
	rm -rf $(BUILD)/loricaos-transformer.iso $(BUILD)/transformer-isodir $(BUILD)/transformer
	rm -rf $(BUILD)/loricaos-compute.iso $(BUILD)/compute-isodir
	rm -rf $(foreach suite,$(TEST_SUITES) soak-desktop,$(BUILD)/rootfs-$(suite).img) \
	       $(BUILD)/loricaos-diagnostics.iso $(BUILD)/diagnostics-isodir \
	       $(BUILD)/loricaos-ffsmoke.iso $(BUILD)/ffsmoke-isodir $(BUILD)/loricaos-soak.iso $(BUILD)/soak-isodir
	rm -rf $(BUILD)/loricaos-desktop.iso $(BUILD)/loricaos-server.iso $(BUILD)/loricaos-test.iso \
	       $(BUILD)/loricaos-desktop-dev.iso $(BUILD)/desktop-dev-isodir \
	       $(BUILD)/loricaos-desktop-nvidia.iso $(BUILD)/desktop-nvidia-isodir \
	       $(BUILD)/desktop-isodir $(BUILD)/server-isodir $(BUILD)/selftest-isodir \
	       $(BUILD)/rootfs-desktop.img $(BUILD)/rootfs-server.img \
	       $(RECOVERY_ROOTFS) \
	       $(BUILD)/esp-desktop.img $(BUILD)/esp-server.img \
	       $(BUILD)/esp-desktop.img.conf $(BUILD)/esp-server.img.conf
