CC = ../../../build/musl-dynamic/usr/bin/musl-gcc
CFLAGS = -O2 -fno-pie -no-pie -Wl,--build-id=none -Wall -Wextra \
         -I../../lib/glyph -I../../lib/libinstall

disk-utility.elf: main.c layout.c layout.h ../../lib/glyph/usb_events.h ../../lib/glyph/libglyph.a ../../lib/libinstall/libinstall.a
	$(CC) $(CFLAGS) -o $@ $(filter %.c %.a,$^)

clean:
	rm -f disk-utility.elf
