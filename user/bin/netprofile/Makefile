CC = ../../../build/musl-dynamic/usr/bin/musl-gcc
CFLAGS = -O2 -fno-pie -no-pie -Wl,--build-id=none -Wall -Wextra -I../../lib/libinstall

netprofile.elf: main.c ../../lib/network_profile.c ../../lib/network_profile.h ../../lib/netcfg.h \
                ../../lib/libinstall/libinstall.a
	$(CC) $(CFLAGS) -o $@ $(filter %.c %.a,$^)

clean:
	rm -f netprofile.elf
