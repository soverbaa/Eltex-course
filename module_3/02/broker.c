#define _POSIX_C_SOURCE 200809L

#include "common.h"

#include <stdlib.h>
#include <signal.h>
#include <limits.h>
#include <time.h>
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

static int valid_pid(const char *text, pid_t *pid)
{
    char *end;
    long value = strtol(text, &end, 10);

    if (*text == '\0' || *end != '\0' ||
        value <= 0 || value > INT_MAX)
        return 0;

    *pid = (pid_t)value;
    return (long)*pid == value;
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

static void remove_dead_subscribers(void)
{
    Subscriber **p = &subscribers;

    while (*p) {
        Subscriber *s = *p;

        if (kill(s->pid, 0) < 0 && errno == ESRCH) {
            *p = s->next;
            free(s);
        } else {
            p = &s->next;
        }
    }
}

static void publish(pid_t pid, const char *topic, const char *payload)
{
    add_publisher(pid);
    remove_dead_subscribers();

    for (Subscriber *s = subscribers; s; s = s->next) {
        if (strcmp(s->topic, topic) != 0)
            continue;

        Message msg = { .type = (long)s->pid };

        int n = snprintf(msg.text, sizeof(msg.text),
                         "[%s] %s", topic, payload);

        if (n < 0 || n >= TEXT_SIZE) {
            fprintf(stderr, "[Broker] Сообщение слишком длинное\n");
            continue;
        }

        if (msgsnd(queue_id, &msg, (size_t)n + 1, IPC_NOWAIT) < 0) {
            if (errno == EIDRM || errno == EINVAL) {
                stopping = 1;
                return;
            }

            if (errno != EAGAIN)
                perror("msgsnd");
        }
    }
}

static void process_message(char *text)
{
    char *command = strchr(text, ',');
    if (!command)
        return;

    *command++ = '\0';

    char *pid_text = strchr(command, ',');
    if (!pid_text)
        return;

    *pid_text++ = '\0';

    pid_t pid;

    if (!valid_pid(command, &pid))
        return;

    if (strcmp(text, "subscribe") == 0) {
        if (strchr(pid_text, ',') || !valid_topic(pid_text))
            return;

        subscribe(pid, pid_text);
    }
    else if (strcmp(text, "unsubscribe") == 0) {
        if (strchr(pid_text, ',') || !valid_topic(pid_text))
            return;

        unsubscribe(pid, pid_text);
    }
    else if (strcmp(text, "send") == 0) {
        char *payload = strchr(pid_text, ',');
        if (!payload)
            return;

        *payload++ = '\0';

        if (!valid_topic(pid_text))
            return;

        publish(pid, pid_text, payload);
    }
}

static void free_lists(void)
{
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
}

static void shutdown_broker(void)
{
    printf("\n[Broker] Завершение работы...\n");

    for (Publisher *p = publishers; p; p = p->next)
        kill(p->pid, SIGINT);

    for (Subscriber *s = subscribers; s; s = s->next) {
        int first = 1;

        for (Subscriber *prev = subscribers; prev != s; prev = prev->next) {
            if (prev->pid == s->pid) {
                first = 0;
                break;
            }
        }

        if (first)
            kill(s->pid, SIGINT);
    }

    if (queue_id >= 0)
        msgctl(queue_id, IPC_RMID, NULL);

    free_lists();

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
    fflush(stdout);

    time_t last_activity = time(NULL);

    while (!stopping) {
        Message msg;

        ssize_t n = msgrcv(queue_id, &msg, sizeof(msg.text), 1,
                           IPC_NOWAIT);

        if (n >= 0) {
            msg.text[n < TEXT_SIZE ? n : TEXT_SIZE - 1] = '\0';

            process_message(msg.text);

            last_activity = time(NULL);
            continue;
        }

        if (errno == EIDRM || errno == EINVAL)
            break;

        if (errno != ENOMSG && errno != EINTR) {
            perror("msgrcv");
            break;
        }

        if (difftime(time(NULL), last_activity) >= BROKER_TIMEOUT) {
            printf("[Broker] Истекло время ожидания\n");
            break;
        }

        sleep(1);
    }

    shutdown_broker();
    return 0;
}
