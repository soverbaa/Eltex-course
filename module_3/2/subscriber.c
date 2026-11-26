#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>

static volatile sig_atomic_t stopping = 0;

static void handle_signal(int sig)
{
    (void)sig;
    stopping = 1;
}

static int send_subscription(int queue_id, const char *command,
                             const char *topic)
{
    Message msg = { .type = 1 };
    int n = snprintf(msg.text, sizeof(msg.text),
                     "%s,%d,%s", command, getpid(), topic);

    if (n < 0 || n >= TEXT_SIZE)
        return -1;

    return msgsnd(queue_id, &msg, (size_t)n + 1, 0);
}

int main(int argc, char **argv)
{
    if (argc < 3 || strcmp(argv[1], "-s") != 0) {
        fprintf(stderr, "Использование: %s -s topic1 [topic2 ...]\n",
                argv[0]);
        return 1;
    }

    for (int i = 2; i < argc; i++) {
        if (strlen(argv[i]) >= TOPIC_SIZE || strchr(argv[i], ',')) {
            fprintf(stderr, "Некорректная тема: %s\n", argv[i]);
            return 1;
        }
    }

    int queue_id = msgget(QUEUE_KEY, 0600);
    if (queue_id < 0) {
        fprintf(stderr, "Брокер не запущен\n");
        return 1;
    }

    struct sigaction sa = {0};
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    printf("[Subscriber] PID: %d\n", getpid());

    int subscribed = 0;

    for (int i = 2; i < argc; i++) {
        if (send_subscription(queue_id, "subscribe", argv[i]) < 0) {
            perror("subscribe");
            stopping = 1;
            break;
        }

        printf("[Subscriber] Подписка: %s\n", argv[i]);
        subscribed++;
    }

    while (!stopping) {
        Message msg;
        ssize_t n = msgrcv(queue_id, &msg, sizeof(msg.text),
                           (long)getpid(), 0);

        if (n >= 0) {
            msg.text[n < TEXT_SIZE ? n : TEXT_SIZE - 1] = '\0';
            printf("%s\n", msg.text);
            fflush(stdout);
        } else if (errno == EINTR) {
            continue;
        } else if (errno == EIDRM || errno == EINVAL) {
            printf("[Subscriber] Брокер завершил работу\n");
            break;
        } else {
            perror("msgrcv");
            break;
        }
    }

    for (int i = 0; i < subscribed; i++) {
        if (send_subscription(queue_id, "unsubscribe", argv[i]) < 0 &&
            errno != EIDRM && errno != EINVAL)
            perror("unsubscribe");
    }

    printf("[Subscriber] Завершение работы\n");
    return 0;
}
