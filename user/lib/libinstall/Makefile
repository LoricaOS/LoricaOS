MUSL_DIR = ../../../build/musl-dynamic
CC       = $(MUSL_DIR)/usr/bin/musl-gcc
CFLAGS   = -O2 -fno-pie -no-pie -Wall -Wextra \
           -fno-stack-protector -Wl,--build-id=none \
           -I../../../build/bearssl-install/include

TARGET = libinstall.a
SRCS   = devices.c gpt.c copy.c cryptroot_crypto.c ext2_grow.c ext2_repair.c media.c credentials.c run.c install_elevate.c
OBJS   = $(SRCS:.c=.o)
ZLIB   = ../../../build/installer-zlib
INFLATE = $(addprefix $(ZLIB)/,inflate.o inftrees.o inffast.o adler32.o zutil.o)

$(TARGET): $(OBJS) $(INFLATE)
	rm -f $@
	$(AR) rcs $@ $^

# Only the two installers reference the decoder. No runtime library or
# gzip/file I/O support, and the small authorization archive stays independent.
$(ZLIB)/.ready: ../../../tools/fetch-installer-zlib.sh
	sh $<

$(INFLATE): $(ZLIB)/.ready Makefile
	$(CC) $(CFLAGS) -DNO_GZIP -c -o $@ $(@:.o=.c)

media.o: $(ZLIB)/.ready
media.o: CFLAGS += -I$(ZLIB)

# Standalone archive for administrative tools which need only authorization.
libelevate.a: install_elevate.o
	$(AR) rcs $@ $^

%.o: %.c $(wildcard *.h)
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(TARGET) libelevate.a $(OBJS) $(INFLATE)
