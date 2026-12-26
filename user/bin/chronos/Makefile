MUSL_DIR   = ../../../build/musl-dynamic
CC         = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS     = -O2 -Wall -Wextra -fno-pie -no-pie -Wl,--build-id=none
TARGET     = chronos

$(TARGET): main.c ../../lib/netcfg.h
	$(CC) $(CFLAGS) -o $(TARGET) main.c

clean:
	rm -f $(TARGET)
