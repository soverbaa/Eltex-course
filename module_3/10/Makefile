CC = gcc
CFLAGS = -std=c17 -Wall -Wextra -Wpedantic -g

TARGET = taxi
OBJS = dispatcher.o driver.o

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) $(OBJS) -o $(TARGET)

dispatcher.o: dispatcher.c common.h driver.h
	$(CC) $(CFLAGS) -c dispatcher.c

driver.o: driver.c common.h driver.h
	$(CC) $(CFLAGS) -c driver.c

clean:
	rm -f $(TARGET) $(OBJS)