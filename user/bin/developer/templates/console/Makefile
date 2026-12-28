CC = tcc
CFLAGS = -Wall
app: main.o
	$(CC) -static main.o -o app
main.o: main.c
	$(CC) $(CFLAGS) -c main.c -o main.o
