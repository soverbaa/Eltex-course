CC = gcc
CFLAGS = -std=c17 -Wall -Wextra -Wpedantic -g

all: server client

server: server.c
	$(CC) $(CFLAGS) server.c -o server

client: client.c
	$(CC) $(CFLAGS) client.c -o client

clean:
	rm -f server client received_*