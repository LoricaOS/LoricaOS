MUSL_DIR   = ../../../build/musl-dynamic
CC         = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS     = -O2 -fno-pie -no-pie -Wall -Wl,--build-id=none \
             -I../../lib/glyph -I../../lib/glyph/audio \
             -I../../lib/libinstall
TARGET     = gui-installer.elf
GLYPH      = ../../lib/glyph/libglyph.a
LIBINSTALL = ../../lib/libinstall/libinstall.a
BEARSSL    = ../../../build/bearssl-install

AUDIO = ../../lib/glyph/audio
SRCS = main.c scene.c music.c hardware.c $(AUDIO)/audio.c

$(TARGET): $(SRCS) scene.h music.h hardware.h ../../lib/netcfg.h $(wildcard $(AUDIO)/*.h) $(GLYPH) $(LIBINSTALL) Makefile
	$(CC) $(CFLAGS) -o $@ $(SRCS) \
	    -L../../lib/libinstall -linstall \
	    -L../../lib/glyph -lglyph \
	    -L$(BEARSSL)/lib -lbearssl -lcrypt

$(GLYPH):
	$(MAKE) -C ../../lib/glyph

$(LIBINSTALL):
	$(MAKE) -C ../../lib/libinstall

clean:
	rm -f $(TARGET) *.o
