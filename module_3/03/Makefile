CC = gcc
CFLAGS = -std=c17 -Wall -Wextra -Wpedantic -g -pthread
LDFLAGS = -lrt -pthread

.PHONY: all clean

all: chat

chat: chat.c
	$(CC) $(CFLAGS) chat.c -o chat $(LDFLAGS)

clean:
	rm -f chat
