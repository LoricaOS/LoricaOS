MUSL_DIR = ../../../build/musl-dynamic
CC = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS = -O2 -fno-pie -no-pie -Wall
AR = ar

# Source set mirrors canonical glyph's libglyph object list (see
# ~/Developer/glyph Makefile GLYPH_OBJS) so this vendored copy — built into the
# base image for the gui-installer — stays a faithful, current snapshot of the
# toolkit the apps fetch, rather than drifting behind it. glyph_cursor.c +
# layout.c were added in glyph 1.1.x.
SRCS = draw.c theme.c window.c \
       font.c lumen_client.c glyph_term.c apps.c icons.c image_load.c \
       glyph_cursor.c layout.c
OBJS = $(SRCS:.c=.o)

all: libglyph.a

HOST_CC ?= cc
TEST_CFLAGS = -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer
.PHONY: all test clean
test:
	@set -eu; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT HUP INT TERM; \
	$(HOST_CC) $(TEST_CFLAGS) -UNDEBUG -pthread lumen_client_test.c lumen_client.c -o "$$tmp/lumen"; \
	"$$tmp/lumen"; \
	$(HOST_CC) $(TEST_CFLAGS) -UNDEBUG window_test.c window.c draw.c font.c theme.c -lm -o "$$tmp/window"; \
	"$$tmp/window"; \
	$(HOST_CC) $(TEST_CFLAGS) -UNDEBUG -Wno-deprecated-declarations \
	    glyph_term_test.c glyph_term.c draw.c font.c theme.c -lm -o "$$tmp/term"; \
	"$$tmp/term"; \
	$(HOST_CC) $(TEST_CFLAGS) -UNDEBUG text_elide_test.c draw.c font.c theme.c -lm -o "$$tmp/test"; \
	bash ../../../tools/stage-desktop-fonts.sh "$$tmp/fonts"; \
	$(HOST_CC) $(TEST_CFLAGS) -UNDEBUG visual_test.c icons.c glyph_cursor.c draw.c font.c theme.c -lm -o "$$tmp/visual"; \
	"$$tmp/visual" "$$tmp/fonts/LoricaSans-Regular.ttf"; \
	cmp "$$tmp/fonts/LoricaSans-Regular.ttf" "$$tmp/fonts/Inter-Regular.ttf"; \
	cmp "$$tmp/fonts/LoricaMono-Regular.ttf" "$$tmp/fonts/JetBrainsMono-Regular.ttf"; \
	for font in "$$tmp/fonts/LoricaSans-Regular.ttf" "$$tmp/fonts/LoricaMono-Regular.ttf" "$(TEST_FONT)"; do \
	    if [ -n "$$font" ]; then ASAN_OPTIONS=detect_leaks=0 "$$tmp/test" "$$font"; fi; \
	done

%.o: %.c $(wildcard *.h) Makefile
	$(CC) $(CFLAGS) -c -o $@ $<

libglyph.a: $(OBJS)
	$(AR) rcs $@ $(OBJS)

clean:
	rm -f libglyph.a *.o
