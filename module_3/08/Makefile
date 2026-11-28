CC = gcc
CFLAGS = -std=c17 -Wall -Wextra -Wpedantic -g

TARGET = sniffer

all: $(TARGET)

$(TARGET): sniffer.c
	$(CC) $(CFLAGS) sniffer.c -o $(TARGET)

clean:
	rm -f $(TARGET) capture.txt

run: $(TARGET)
	sudo ./$(TARGET)

.PHONY: all clean run
