# Build against the same musl and Glyph snapshot as the v2 desktop.
OS := ../../..
MUSL_CC ?= $(OS)/build/musl-dynamic/usr/bin/musl-gcc
GLYPH ?= $(OS)/user/lib/glyph
HOST_CC ?= cc
WARN := -Wall -Wextra -Werror

.PHONY: all
all: launcher.elf lantern.elf

launcher.elf: launcher.c launch.h ../interactive.h ../view/frame.c ../view/frame.h
	$(MUSL_CC) -std=gnu11 -O2 -fno-pie -no-pie -Wl,--build-id=none \
	  $(WARN) -o $@ launcher.c ../view/frame.c

lantern.elf: main.c browser.c browser.h ../interactive.h launch.h read_frame.c read_frame.h ../view/frame.h $(GLYPH)/libglyph.a
	$(MUSL_CC) -std=c11 -O2 -fno-pie -no-pie -Wl,--build-id=none \
	  $(WARN) -I$(GLYPH) -o $@ main.c browser.c read_frame.c $(GLYPH)/libglyph.a -lm

.PHONY: test clean
test:
	@set -eu; dir=$$(mktemp -d); trap 'rm -rf "$$dir"' EXIT; \
	$(HOST_CC) -std=gnu11 -O1 -g $(WARN) -fsanitize=address,undefined \
	  -fno-omit-frame-pointer frame_test.c read_frame.c ../view/frame.c -o "$$dir/frame-test"; \
	"$$dir/frame-test" "$$dir"; \
	$(HOST_CC) -std=gnu11 -O1 -g $(WARN) -fsanitize=address,undefined \
	  -fno-omit-frame-pointer -DLANTERN_RUNTIME="\"$$dir\"" \
	  -I$(GLYPH) browser_test.c browser.c $(GLYPH)/controls.c \
	  $(GLYPH)/layout.c $(GLYPH)/draw.c $(GLYPH)/font.c $(GLYPH)/theme.c \
	  -Wl,--wrap=poll -lm -o "$$dir/browser-test"; \
	"$$dir/browser-test" "$$dir/pixels" "$(OS)/assets/LoricaSans-Regular.ttf"
	HOST_CC="$(HOST_CC)" python3 launcher_test.py

clean:
	rm -f lantern.elf launcher.elf
