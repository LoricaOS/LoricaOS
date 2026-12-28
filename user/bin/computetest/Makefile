CC = ../../../build/musl-dynamic/usr/bin/musl-gcc
CFLAGS = -O2 -Wall -Wextra -fno-pie -no-pie -s -Wl,--build-id=none
LIB = ../../lib/compute

EXTRA = ../../../tools/compute/q4_test.c ../../../tools/compute/q8_test.c ../../../tools/compute/qk_test.c ../../../tools/compute/fp32_test.c
computetest.elf: main.c $(EXTRA) $(LIB)/compute.h $(LIB)/libcompute.a
	$(CC) $(CPPFLAGS) $(CFLAGS) -DLC_TEST_EMBEDDED -I$(LIB) -o $@ main.c $(EXTRA) $(LIB)/libcompute.a -lpthread

.PHONY: clean
clean:
	rm -f computetest.elf
