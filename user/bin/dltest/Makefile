MUSL_DIR   = ../../../build/musl-dynamic
CC         = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS     = -O2 -s -fno-pie -no-pie -Wl,--build-id=none -Wall

dltest.elf: main.c ../../lib/aegis_netcfg.h ../../lib/boot_cmdline.h ../../lib/tcp_probe.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f *.elf
