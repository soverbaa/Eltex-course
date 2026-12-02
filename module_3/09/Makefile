CC = gcc
CFLAGS = -std=c17 -Wall -Wextra -Wpedantic -g

.PHONY: all clean

all: server client

server: server.o common.o
	$(CC) $(CFLAGS) $^ -o $@

client: client.o common.o
	$(CC) $(CFLAGS) $^ -o $@

%.o: %.c common.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f server client *.o