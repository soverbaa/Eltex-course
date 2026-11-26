
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <mqueue.h>

#define NAME_SIZE 32
#define TEXT_SIZE 960
#define QUEUE_SIZE 10

typedef struct {
    char sender[NAME_SIZE];
    char text[TEXT_SIZE];
} Message;

static volatile sig_atomic_t running = 1;
static mqd_t inbox = (mqd_t)-1;

static void handle_signal(int sig)
{
    (void)sig;
    running = 0;
}

static int valid_name(const char *name)
{
    if (!*name || strlen(name) >= NAME_SIZE)
        return 0;

    for (int i = 0; name[i]; i++)
        if (!isalnum((unsigned char)name[i]) &&
            name[i] != '_' && name[i] != '-')
            return 0;

    return 1;
}

static void *receive_messages(void *arg)
{
    (void)arg;

    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &signals, NULL);

    Message msg;

    while (running) {
        ssize_t n = mq_receive(inbox, (char *)&msg,
                               sizeof(msg), NULL);

        if (n >= 0) {
            msg.sender[NAME_SIZE - 1] = '\0';
            msg.text[TEXT_SIZE - 1] = '\0';

            printf("\n[%s]: %s\n> ", msg.sender, msg.text);
            fflush(stdout);
        } else if (errno == EAGAIN || errno == EINTR) {
            struct timespec delay = {0, 100000000};
            nanosleep(&delay, NULL);
        } else {
            perror("mq_receive");
            break;
        }
    }

    return NULL;
}

static int send_message(const char *sender, const char *recipient,
                        const char *text)
{
    char queue_name[NAME_SIZE + 8];
    snprintf(queue_name, sizeof(queue_name), "/chat_%s", recipient);

    mqd_t queue = mq_open(queue_name, O_WRONLY | O_NONBLOCK);
    if (queue == (mqd_t)-1) {
        if (errno == ENOENT)
            fprintf(stderr, "Пользователь %s не найден\n", recipient);
        else
            perror("mq_open");
        return -1;
    }

    Message msg = {0};
    snprintf(msg.sender, sizeof(msg.sender), "%s", sender);
    snprintf(msg.text, sizeof(msg.text), "%s", text);

    int result = mq_send(queue, (const char *)&msg,
                         sizeof(msg), 0);

    if (result < 0)
        perror("mq_send");

    mq_close(queue);
    return result;
}

int main(int argc, char **argv)
{
    if (argc != 2 || !valid_name(argv[1])) {
        fprintf(stderr, "Использование: %s username\n", argv[0]);
        return 1;
    }

    char queue_name[NAME_SIZE + 8];
    snprintf(queue_name, sizeof(queue_name), "/chat_%s", argv[1]);

    struct mq_attr attr = {0};
    attr.mq_maxmsg = QUEUE_SIZE;
    attr.mq_msgsize = sizeof(Message);

    inbox = mq_open(queue_name, O_CREAT | O_EXCL | O_RDONLY |
                    O_NONBLOCK, 0600, &attr);

    if (inbox == (mqd_t)-1) {
        if (errno == EEXIST)
            fprintf(stderr, "Пользователь с таким именем уже запущен\n");
        else
            perror("mq_open");
        return 1;
    }

    struct sigaction sa = {0};
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    pthread_t receiver;
    if (pthread_create(&receiver, NULL, receive_messages, NULL) != 0) {
        perror("pthread_create");
        mq_close(inbox);
        mq_unlink(queue_name);
        return 1;
    }

    printf("Чат запущен. Пользователь: %s\n", argv[1]);
    printf("Формат сообщения: получатель: текст\n");
    printf("Например: bob: Привет!\n");
    printf("Ctrl+C — выход\n\n> ");
    fflush(stdout);

    char line[TEXT_SIZE + NAME_SIZE];

    while (running && fgets(line, sizeof(line), stdin)) {
        line[strcspn(line, "\n")] = '\0';

        char *separator = strchr(line, ':');
        if (!separator) {
            printf("Формат: получатель: текст\n> ");
            fflush(stdout);
            continue;
        }

        *separator = '\0';
        char *recipient = line;
        char *text = separator + 1;

        while (*recipient == ' ')
            recipient++;

        char *end = recipient + strlen(recipient);
        while (end > recipient && end[-1] == ' ')
            *--end = '\0';

        while (*text == ' ')
            text++;

        if (!valid_name(recipient) || !*text) {
            printf("Некорректное сообщение\n> ");
            fflush(stdout);
            continue;
        }

        send_message(argv[1], recipient, text);

        if (running) {
            printf("> ");
            fflush(stdout);
        }
    }

    running = 0;
    pthread_join(receiver, NULL);

    mq_close(inbox);
    mq_unlink(queue_name);

    printf("\nЧат завершён\n");
    return 0;
}
