MUSL_DIR = ../../../build/musl-dynamic
CC       = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS   = -static -O2 -s -fno-pie -no-pie -Wl,--build-id=none

shell.elf: main.c ../../lib/console_session.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f shell.elf
