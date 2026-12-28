MUSL_DIR   = ../../../build/musl-dynamic
CC         = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS     = -O2 -Wall -Wextra -fno-pie -no-pie -Wl,--build-id=none
TARGET     = vigictl

$(TARGET): main.c ../../lib/vigil_control.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET)
