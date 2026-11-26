CC = clang
CFLAGS = -std=c17 -Wall -Wextra -Wpedantic -g

all: broker publisher subscriber

broker: broker.c common.h
	$(CC) $(CFLAGS) broker.c -o broker

publisher: publisher.c common.h
	$(CC) $(CFLAGS) publisher.c -o publisher

subscriber: subscriber.c common.h
	$(CC) $(CFLAGS) subscriber.c -o subscriber

clean:
	rm -f broker publisher subscriber
