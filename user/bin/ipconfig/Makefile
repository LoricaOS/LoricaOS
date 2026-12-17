CC = ../../../build/musl-dynamic/usr/bin/musl-gcc
CFLAGS = -O2 -fno-pie -no-pie -Wl,--build-id=none -Wall -Wextra \
         -I../../lib/glyph -I../../lib/libinstall

ipconfig.elf: main.c ../../lib/network_profile.c ../../lib/network_profile.h ../../lib/netcfg.h \
              ../../lib/glyph/libglyph.a ../../lib/libinstall/libinstall.a
	$(CC) $(CFLAGS) -o $@ $(filter %.c %.a,$^)

clean:
	rm -f ipconfig.elf
