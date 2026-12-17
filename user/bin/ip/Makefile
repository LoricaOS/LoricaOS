MUSL_DIR   = ../../../build/musl-dynamic
CC         = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS     = -O2 -s -fno-pie -no-pie -Wl,--build-id=none

ip.elf: main.c diagnose.h ../../lib/netcfg.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f *.elf
