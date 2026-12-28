MUSL_DIR   = ../../../build/musl-dynamic
CC         = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS     = -O2 -s -fno-pie -no-pie -pthread -Wl,--build-id=none

mmfaultstress.elf: main.c ../../lib/boot_cmdline.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f *.elf
