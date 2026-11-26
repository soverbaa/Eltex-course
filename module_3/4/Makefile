CC = gcc
CFLAGS = -std=c17 -Wall -Wextra -Wpedantic -g

TARGET = producer_consumer

all: $(TARGET)

$(TARGET): main.c
	$(CC) $(CFLAGS) main.c -o $(TARGET)

clean:
	rm -f $(TARGET)
