CC      = musl-gcc
CFLAGS  = -static -O2 -Wall -Wextra
TARGET  = vigil

$(TARGET): main.c ../../lib/aegis_power.h ../../lib/vigil_control.h ../../lib/boot_cmdline.h ../../lib/first_boot.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET)
