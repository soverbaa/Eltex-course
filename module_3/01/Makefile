CC = clang
CFLAGS = -std=c17 -Wall -Wextra -Wpedantic -g

TARGET = copier

all: $(TARGET)

$(TARGET): main.c
	$(CC) $(CFLAGS) main.c -o $(TARGET)

clean:
	rm -f $(TARGET) *.copy
