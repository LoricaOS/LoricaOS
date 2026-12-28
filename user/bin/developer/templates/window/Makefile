CC = tcc
CFLAGS = -Wall -I/usr/include/glyph
app: main.o
	$(CC) -static main.o -lglyph -o app
main.o: main.c
	$(CC) $(CFLAGS) -c main.c -o main.o
