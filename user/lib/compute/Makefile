CC = ../../../build/musl-dynamic/usr/bin/musl-gcc
CFLAGS = -O3 -Wall -Wextra -fno-fast-math
OBJS = compute.o fp32.o q4.o q8.o qk.o

libcompute.a: $(OBJS)
	$(AR) rcs $@ $^

$(OBJS): kernels.h compute.h
q4.o q8.o qk.o: quant.h

.PHONY: clean
clean:
	rm -f $(OBJS) libcompute.a
