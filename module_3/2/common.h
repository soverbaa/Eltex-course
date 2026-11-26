#ifndef COMMON_H
#define COMMON_H

#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>

#define QUEUE_KEY ((key_t)0x4D335151)
#define TEXT_SIZE 1024
#define TOPIC_SIZE 64

typedef struct {
    long type;
    char text[TEXT_SIZE];
} Message;

#endif
