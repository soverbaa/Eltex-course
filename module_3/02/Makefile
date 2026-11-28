
CC = clang
CFLAGS = -std=c17 -Wall -Wextra -Wpedantic -g

PROGRAMS = broker publisher subscriber

.PHONY: all clean check test

all: $(PROGRAMS)

broker: broker.c common.h
	$(CC) $(CFLAGS) broker.c -o broker

publisher: publisher.c common.h
	$(CC) $(CFLAGS) publisher.c -o publisher

subscriber: subscriber.c common.h
	$(CC) $(CFLAGS) subscriber.c -o subscriber

check: check.c
	$(CC) $(CFLAGS) check.c -o check
	./check

test: all check
	bash test.sh

clean:
	rm -f $(PROGRAMS) check
