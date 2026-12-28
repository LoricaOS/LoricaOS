CC = ../../../build/musl-dynamic/usr/bin/musl-gcc
CFLAGS = -O3 -Wall -Wextra -fno-fast-math
CPPFLAGS += -I../compute
OBJS = forward.o gguf.o tokenizer.o qwen_tokenizer.o

libtransformer.a: $(OBJS)
	$(AR) rcs $@ $^

$(OBJS): transformer.h ../compute/compute.h
forward.o gguf.o: shape.h
tokenizer.o qwen_tokenizer.o: qwen_tokenizer.h
qwen_tokenizer.o: qwen_categories.h

.PHONY: clean
clean:
	rm -f $(OBJS) libtransformer.a
