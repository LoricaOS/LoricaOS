MUSL_DIR = ../../../build/musl-dynamic
CC       = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS   = -O2 -fno-pie -no-pie -Wall -Wextra \
           -fno-stack-protector -Wl,--build-id=none \
           -I../../../build/bearssl-install/include

TARGET = libinstall.a
SRCS   = gpt.c copy.c cryptroot_crypto.c ext2_grow.c ext2_repair.c disks.c credentials.c run.c install_elevate.c
OBJS   = $(SRCS:.c=.o)

$(TARGET): $(OBJS) Makefile
	# Rebuild the archive so removed objects cannot survive incremental builds.
	rm -f $@
	ar rcs $@ $(OBJS)

# Standalone archive for administrative tools which need only authorization.
libelevate.a: install_elevate.o
	ar rcs $@ $^

run.o: ../first_boot.h ../aegis_sync.h

%.o: %.c $(wildcard *.h)
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(TARGET) libelevate.a $(OBJS)
