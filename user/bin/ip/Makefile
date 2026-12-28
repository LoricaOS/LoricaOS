MUSL_DIR   = ../../../build/musl-dynamic
CC         = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS     = -O2 -s -fno-pie -no-pie -Wl,--build-id=none

ip.elf: main.c ../../lib/aegis_netcfg.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f *.elf
