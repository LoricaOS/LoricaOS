CC      = ../../../build/musl-dynamic/usr/bin/musl-gcc
CFLAGS  = -O2 -static -Wall -Wextra -I../../lib/libauth

login.elf: main.c Makefile ../../lib/libauth/libauth.a \
           ../../lib/libinstall/admin_targets.h ../../lib/libinstall/password_input.h
	$(CC) $(CFLAGS) -o login.elf main.c -L../../lib/libauth -lauth

../../lib/libauth/libauth.a:
	$(MAKE) -C ../../lib/libauth

clean:
	rm -f login.elf *.o
