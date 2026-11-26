#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <errno.h>
#include <unistd.h>

typedef struct Subscriber {
    pid_t pid;
    char topic[TOPIC_SIZE];
    struct Subscriber *next;
} Subscriber;

typedef struct Publisher {
    pid_t pid;
    struct Publisher *next;
} Publisher;

static volatile sig_atomic_t stopping = 0;
static int queue_id = -1;
static Subscriber *subscribers = NULL;
static Publisher *publishers = NULL;

static void handle_signal(int sig)
{
    (void)sig;
    stopping = 1;
}

static void add_publisher(pid_t pid)
{
    for (Publisher *p = publishers; p; p = p->next)
        if (p->pid == pid)
            return;

    Publisher *p = malloc(sizeof(*p));
    if (!p)
        return;

    p->pid = pid;
    p->next = publishers;
    publishers = p;
}

static void subscribe(pid_t pid, const char *topic)
{
    for (Subscriber *s = subscribers; s; s = s->next)
        if (s->pid == pid && strcmp(s->topic, topic) == 0)
            return;

    Subscriber *s = malloc(sizeof(*s));
    if (!s)
        return;

    s->pid = pid;
    snprintf(s->topic, sizeof(s->topic), "%s", topic);
    s->next = subscribers;
    subscribers = s;

    printf("[Broker] PID %d подписался на %s\n", pid, topic);
}

static void unsubscribe(pid_t pid, const char *topic)
{
    Subscriber **p = &subscribers;

    while (*p) {
        Subscriber *s = *p;

        if (s->pid == pid && strcmp(s->topic, topic) == 0) {
            *p = s->next;
            free(s);
            printf("[Broker] PID %d отписался от %s\n", pid, topic);
            return;
        }
        p = &s->next;
    }
}

static void process_message(char *text)
{
    char *command = strtok(text, ",");
    char *pid_text = strtok(NULL, ",");
    char *topic = strtok(NULL, ",");

    if (!command || !pid_text || !topic)
        return;

    char *end;
    long value = strtol(pid_text, &end, 10);
    if (*end != '\0' || value <= 0)
        return;

    pid_t pid = (pid_t)value;

    if (strcmp(command, "subscribe") == 0) {
        subscribe(pid, topic);
    } else if (strcmp(command, "unsubscribe") == 0) {
        unsubscribe(pid, topic);
    } else if (strcmp(command, "send") == 0) {
        add_publisher(pid);

        char *payload = strtok(NULL, "");
        if (!payload)
            payload = "";

        for (Subscriber *s = subscribers; s; s = s->next) {
            if (strcmp(s->topic, topic) != 0)
                continue;

            Message msg = { .type = (long)s->pid };
            snprintf(msg.text, sizeof(msg.text),
                     "[%s] %s", topic, payload);

            if (msgsnd(queue_id, &msg, strlen(msg.text) + 1, 0) < 0 &&
                errno != EIDRM && errno != EINVAL)
                perror("msgsnd");
        }
    }
}

static void shutdown_broker(void)
{
    printf("\n[Broker] Завершение работы...\n");

    for (Publisher *p = publishers; p; p = p->next)
        kill(p->pid, SIGINT);

    for (Subscriber *s = subscribers; s; s = s->next)
        kill(s->pid, SIGINT);

    if (queue_id >= 0)
        msgctl(queue_id, IPC_RMID, NULL);

    while (subscribers) {
        Subscriber *next = subscribers->next;
        free(subscribers);
        subscribers = next;
    }

    while (publishers) {
        Publisher *next = publishers->next;
        free(publishers);
        publishers = next;
    }

    printf("[Broker] Очередь удалена\n");
}

int main(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], "-b") != 0) {
        fprintf(stderr, "Использование: %s -b\n", argv[0]);
        return 1;
    }

    queue_id = msgget(QUEUE_KEY, IPC_CREAT | IPC_EXCL | 0600);
    if (queue_id < 0) {
        if (errno == EEXIST)
            fprintf(stderr, "Брокер уже запущен\n");
        else
            perror("msgget");
        return 1;
    }

    struct sigaction sa = {0};
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    printf("[Broker] Запущен. PID: %d\n", getpid());

    while (!stopping) {
        Message msg;
        ssize_t n = msgrcv(queue_id, &msg, sizeof(msg.text), 1, 0);

        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EIDRM || errno == EINVAL)
                break;
            perror("msgrcv");
            break;
        }

        msg.text[n < TEXT_SIZE ? n : TEXT_SIZE - 1] = '\0';
        process_message(msg.text);
    }

    shutdown_broker();
    return 0;
}
