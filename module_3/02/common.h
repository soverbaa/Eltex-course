#ifndef COMMON_H
#define COMMON_H

#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

#define QUEUE_KEY ((key_t)0x4D335151)

#define TEXT_SIZE 1024
#define TOPIC_SIZE 64

#define BROKER_TIMEOUT 30

typedef struct {
    long type;
    char text[TEXT_SIZE];
} Message;

// проверка корректности темы
static inline int valid_topic(const char *topic)
{
    return topic != NULL &&
           topic[0] != '\0' &&
           strlen(topic) < TOPIC_SIZE &&
           strchr(topic, ',') == NULL;
}

// отправка сообщения в очередь
static inline int send_message(int queue_id, long type,
                               const char *text)
{
    if (queue_id < 0 || type <= 0 || text == NULL) {
        errno = EINVAL;
        return -1;
    }

    Message msg = { .type = type };

    int n = snprintf(msg.text, sizeof(msg.text), "%s", text);

    if (n < 0 || n >= TEXT_SIZE) {
        errno = EMSGSIZE;
        return -1;
    }

    return msgsnd(queue_id, &msg, (size_t)n + 1, 0);
}

// получение доступа к очереди брокера
static inline int get_queue(void)
{
    return msgget(QUEUE_KEY, 0600);
}

#endif
