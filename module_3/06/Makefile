
CC = gcc
CFLAGS = -std=c17 -Wall -Wextra -Wpedantic -g

TARGET = chat

all: $(TARGET)

$(TARGET): chat.c
	$(CC) $(CFLAGS) chat.c -o $(TARGET)

test: $(TARGET)
	./test.sh

clean:
	rm -f $(TARGET)

.PHONY: all test clean
