CC = ../../../build/musl-dynamic/usr/bin/musl-gcc
CFLAGS = -O2 -Wall -Wextra -fno-pie -no-pie -s -Wl,--build-id=none
LIB = ../../lib
LIBS = $(LIB)/transformer/libtransformer.a $(LIB)/compute/libcompute.a
INCLUDES = -DSTORY_AEGIS -I$(LIB)/compute -I$(LIB)/transformer -I.

.PHONY: all clean
all: story.elf storytest.elf storyd.elf

story.elf: main.c
storyd.elf: storyd.c
story.elf storyd.elf: model.c gpu.c model.h wire.c wire.h $(LIBS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(INCLUDES) -o $@ $(filter main.c storyd.c,$^) wire.c model.c gpu.c $(LIBS) -lm -lpthread

storychat.elf: ../../../tools/transformer/chat.c wire.c wire.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(INCLUDES) -o $@ $< wire.c

storytest-gpu.elf: CPPFLAGS += -DSTORY_REQUIRE_GPU
storytest.elf storytest-gpu.elf: ../../../tools/transformer/boot.c model.c gpu.c model.h $(LIBS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(INCLUDES) -o $@ $< model.c gpu.c $(LIBS) -lm -lpthread

storycontext.elf storylatency.elf: CPPFLAGS += -DSTORY_REQUIRE_GPU
storycontext.elf storycontext-cpu.elf: ../../../tools/transformer/context.c
storylatency.elf: ../../../tools/transformer/latency.c
storycontext.elf storycontext-cpu.elf storylatency.elf: model.c gpu.c model.h $(LIBS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(INCLUDES) -o $@ $(filter ../../../tools/transformer/%.c,$^) model.c gpu.c $(LIBS) -lm -lpthread

storycapacity.elf: ../../../tools/transformer/capacity.c Makefile
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $<

clean:
	rm -f story.elf storyd.elf storychat.elf storycontext.elf storycontext-cpu.elf storylatency.elf storytest.elf storytest-gpu.elf storycapacity.elf
