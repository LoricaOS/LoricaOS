MUSL_DIR = ../../../build/musl-dynamic
CC       = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS   = -O2 -static -Wall -Wextra -I../../lib/libauth

login.elf: main.c ../../lib/libauth/libauth.a ../../lib/libinstall/admin_targets.h ../../lib/console_session.h
	$(CC) $(CFLAGS) -o login.elf main.c -L../../lib/libauth -lauth

../../lib/libauth/libauth.a:
	$(MAKE) -C ../../lib/libauth

clean:
	rm -f login.elf *.o
