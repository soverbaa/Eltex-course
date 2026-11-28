CC = gcc
CFLAGS = -std=c17 -Wall -Wextra -Wpedantic -g -pthread
LDFLAGS = -pthread -lrt

TARGET = producer_consumer

all: $(TARGET)

$(TARGET): main.c
	$(CC) $(CFLAGS) main.c -o $(TARGET) $(LDFLAGS)

clean:
	rm -f $(TARGET)
