
#define _POSIX_C_SOURCE 200809L

#include "common.h"

#include <stdlib.h>
#include <signal.h>
#include <unistd.h>

static volatile sig_atomic_t stopping = 0;

static void handle_signal(int sig)
{
    (void)sig;
    stopping = 1;
}

int main(int argc, char **argv)
{
    if (argc != 3 || strcmp(argv[1], "-p") != 0 ||
        !valid_topic(argv[2])) {
        fprintf(stderr, "Использование: %s -p topic\n", argv[0]);
        return 1;
    }

    int queue_id = get_queue();

    if (queue_id < 0) {
        fprintf(stderr, "Брокер не запущен\n");
        return 1;
    }

    struct sigaction sa = {0};
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);

    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    printf("[Publisher] PID: %d, тема: %s\n", getpid(), argv[2]);
    printf("Вводи сообщения. Ctrl+D — выход.\n");

    char line[TEXT_SIZE];

    while (!stopping && fgets(line, sizeof(line), stdin)) {
        line[strcspn(line, "\n")] = '\0';

        char message[TEXT_SIZE];

        int n = snprintf(message, sizeof(message),
                         "send,%d,%s,%s",
                         getpid(), argv[2], line);

        if (n < 0 || n >= TEXT_SIZE) {
            fprintf(stderr, "Сообщение слишком длинное\n");
            continue;
        }

        if (send_message(queue_id, 1, message) < 0) {
            if (errno == EIDRM || errno == EINVAL) {
                printf("[Publisher] Брокер завершил работу\n");
                break;
            }

            if (errno == EINTR && stopping)
                break;

            perror("msgsnd");
            break;
        }
    }

    printf("[Publisher] Завершение работы\n");
    return 0;
}
