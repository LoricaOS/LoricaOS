MUSL_DIR   = ../../../build/musl-dynamic
CC         = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS     = -O2 -Wall -Wextra -fno-pie -no-pie -Wl,--build-id=none
TARGET     = dhcp

$(TARGET): main.c ../../lib/netcfg.h ../../lib/network_profile.h ../../lib/network_profile.c
	$(CC) $(CFLAGS) -o $(TARGET) main.c ../../lib/network_profile.c

clean:
	rm -f $(TARGET)
