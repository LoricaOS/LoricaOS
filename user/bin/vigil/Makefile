MUSL_DIR = ../../../build/musl-dynamic
CC       = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS   = -static -O2 -Wall -Wextra
TARGET   = vigil

$(TARGET): main.c ../../lib/console_session.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET)
