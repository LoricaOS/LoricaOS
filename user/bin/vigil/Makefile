CC      = musl-gcc
CFLAGS  = -static -O2 -Wall -Wextra
TARGET  = vigil

$(TARGET): main.c ../../lib/console_session.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET)
