MUSL_DIR   = ../../../build/musl-dynamic
CC         = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS     = -O2 -s -fno-pie -no-pie -Wl,--build-id=none -Wall

nettest.elf: main.c ../../lib/aegis_netcfg.h ../../lib/tcp_probe.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f *.elf
