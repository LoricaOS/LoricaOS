CC = ../../../build/musl-dynamic/usr/bin/musl-gcc
AUDIO = ../../lib/glyph/audio

startup-chime.elf: main.c $(AUDIO)/audio.c $(wildcard $(AUDIO)/*.h) Makefile
	$(CC) -O2 -fno-pie -no-pie -Wall -Wl,--build-id=none -I$(AUDIO) -o $@ main.c $(AUDIO)/audio.c

clean:
	rm -f startup-chime.elf
