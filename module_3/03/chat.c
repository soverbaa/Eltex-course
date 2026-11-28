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
#include <stdatomic.h>
#include <mqueue.h>
#include <fcntl.h>

#define NAME_SIZE 32
#define TEXT_SIZE 960
#define QUEUE_SIZE 10
#define QUEUE_NAME_SIZE (NAME_SIZE + 4)

#define MSG_PRIORITY 0
#define EXIT_PRIORITY 1

typedef struct {
    char sender[NAME_SIZE];
    char text[TEXT_SIZE];
} Message;

static mqd_t inbox = (mqd_t)-1;
static mqd_t outbox = (mqd_t)-1;

static atomic_bool running = ATOMIC_VAR_INIT(1);
static atomic_bool peer_finished = ATOMIC_VAR_INIT(0);

static volatile sig_atomic_t signal_received = 0;

static pthread_t main_thread;

static void handle_signal(int sig)
{
    (void)sig;
    signal_received = 1;
}

static int valid_name(const char *name)
{
    if (!*name || strlen(name) >= NAME_SIZE)
        return 0;

    for (int i = 0; name[i]; i++) {
        if (!isalnum((unsigned char)name[i]) &&
            name[i] != '_' && name[i] != '-') {
            return 0;
        }
    }

    return 1;
}

static int create_or_open_queues(const char *name, int *creator)
{
    char name1[QUEUE_NAME_SIZE];
    char name2[QUEUE_NAME_SIZE];

    snprintf(name1, sizeof(name1), "/%s_1", name);
    snprintf(name2, sizeof(name2), "/%s_2", name);

    struct mq_attr attr = {0};
    attr.mq_maxmsg = QUEUE_SIZE;
    attr.mq_msgsize = sizeof(Message);

    // Первая очередь: попытка стать создателем.
    inbox = mq_open(name1,
                    O_CREAT | O_EXCL | O_RDONLY | O_NONBLOCK,
                    0600, &attr);

    if (inbox != (mqd_t)-1) {
        *creator = 1;

        // Создатель принимает через первую,
        // отправляет через вторую.
        outbox = mq_open(name2,
                         O_CREAT | O_EXCL | O_WRONLY | O_NONBLOCK,
                         0600, &attr);

        if (outbox == (mqd_t)-1) {
            perror("mq_open name2");

            mq_close(inbox);
            mq_unlink(name1);
            inbox = (mqd_t)-1;

            return -1;
        }

        return 0;
    }

    if (errno != EEXIST) {
        perror("mq_open name1");
        return -1;
    }

    // Первая очередь уже существует:
    // подключаемся как второй процесс.
    *creator = 0;

    // Второй процесс отправляет через первую.
    outbox = mq_open(name1, O_WRONLY | O_NONBLOCK);

    if (outbox == (mqd_t)-1) {
        perror("mq_open name1");
        return -1;
    }

    // При создании очередей первым процессом
    // вторая очередь может появиться чуть позже.
    for (int i = 0; i < 50; i++) {
        inbox = mq_open(name2, O_RDONLY | O_NONBLOCK);

        if (inbox != (mqd_t)-1)
            return 0;

        if (errno != ENOENT)
            break;

        struct timespec delay = {0, 100000000};
        nanosleep(&delay, NULL);
    }

    perror("mq_open name2");

    mq_close(outbox);
    outbox = (mqd_t)-1;

    return -1;
}

static int send_message(const char *sender,
                        const char *text,
                        unsigned int priority)
{
    Message msg = {0};

    snprintf(msg.sender, sizeof(msg.sender), "%s", sender);
    snprintf(msg.text, sizeof(msg.text), "%s", text);

    if (mq_send(outbox, (const char *)&msg,
                sizeof(msg), priority) == -1) {
        perror("mq_send");
        return -1;
    }

    return 0;
}

static int send_exit_message(const char *sender)
{
    Message msg = {0};

    snprintf(msg.sender, sizeof(msg.sender), "%s", sender);
    snprintf(msg.text, sizeof(msg.text), "Завершение работы");

    // Повторяем отправку, если очередь временно заполнена.
    for (int i = 0; i < 30; i++) {
        if (mq_send(outbox, (const char *)&msg,
                    sizeof(msg), EXIT_PRIORITY) == 0) {
            printf("Отправлено сообщение о завершении\n");
            return 0;
        }

        if (errno != EAGAIN) {
            perror("mq_send exit");
            return -1;
        }

        struct timespec delay = {0, 100000000};
        nanosleep(&delay, NULL);
    }

    fprintf(stderr, "Не удалось отправить сообщение о завершении: очередь заполнена\n");
    return -1;
}

static void *receive_messages(void *arg)
{
    const char *side = arg;

    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);

    int err = pthread_sigmask(SIG_BLOCK, &signals, NULL);

    if (err != 0) {
        fprintf(stderr, "pthread_sigmask: %s\n", strerror(err));
        atomic_store(&running, 0);
        pthread_kill(main_thread, SIGINT);
        return NULL;
    }

    Message msg;
    unsigned int priority;

    while (atomic_load(&running)) {
        ssize_t n = mq_receive(inbox,
                               (char *)&msg,
                               sizeof(msg),
                               &priority);

        if (n >= 0) {
            if (n != sizeof(Message)) {
                fprintf(stderr, "Получено сообщение неверного размера\n");
                continue;
            }

            msg.sender[NAME_SIZE - 1] = '\0';
            msg.text[TEXT_SIZE - 1] = '\0';

            if (priority == EXIT_PRIORITY) {
                printf("\n[%s] Собеседник завершил работу\n", side);

                atomic_store(&peer_finished, 1);
                atomic_store(&running, 0);

                // Прерываем ожидание пользовательского ввода
                // в главном потоке.
                pthread_kill(main_thread, SIGINT);

                break;
            }

            if (priority == MSG_PRIORITY) {
                printf("\n[%s]: %s\n> ", msg.sender, msg.text);
                fflush(stdout);
            }
        } else if (errno == EAGAIN || errno == EINTR) {
            struct timespec delay = {0, 100000000};
            nanosleep(&delay, NULL);
        } else {
            perror("mq_receive");
            atomic_store(&running, 0);
            pthread_kill(main_thread, SIGINT);
            break;
        }
    }

    return NULL;
}

int main(int argc, char **argv)
{
    if (argc != 2 || !valid_name(argv[1])) {
        fprintf(stderr, "Использование: %s queue_name\n", argv[0]);
        return 1;
    }

    main_thread = pthread_self();

    struct sigaction sa = {0};
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);

    if (sigaction(SIGINT, &sa, NULL) == -1 ||
        sigaction(SIGTERM, &sa, NULL) == -1) {
        perror("sigaction");
        return 1;
    }

    int creator = 0;

    if (create_or_open_queues(argv[1], &creator) == -1) {
        if (inbox != (mqd_t)-1)
            mq_close(inbox);

        if (outbox != (mqd_t)-1)
            mq_close(outbox);

        return 1;
    }

    const char *side = creator ? "Процесс 1" : "Процесс 2";

    printf("Чат запущен: %s\n", argv[1]);
    printf("Роль: %s\n", side);
    printf("Обычные сообщения имеют приоритет %d\n", MSG_PRIORITY);
    printf("Сообщение завершения имеет приоритет %d\n", EXIT_PRIORITY);
    printf("Ctrl+C — выход\n\n> ");
    fflush(stdout);

    pthread_t receiver;

    int err = pthread_create(&receiver, NULL,
                             receive_messages, (void *)side);

    if (err != 0) {
        fprintf(stderr, "pthread_create: %s\n", strerror(err));

        mq_close(inbox);
        mq_close(outbox);

        if (creator) {
            char name1[QUEUE_NAME_SIZE];
            char name2[QUEUE_NAME_SIZE];

            snprintf(name1, sizeof(name1), "/%s_1", argv[1]);
            snprintf(name2, sizeof(name2), "/%s_2", argv[1]);

            mq_unlink(name1);
            mq_unlink(name2);
        }

        return 1;
    }

    char line[TEXT_SIZE];

    while (atomic_load(&running) && !signal_received) {
        if (fgets(line, sizeof(line), stdin) == NULL) {
            if (errno == EINTR) {
                clearerr(stdin);
                continue;
            }

            break;
        }

        line[strcspn(line, "\n")] = '\0';

        if (!*line)
            continue;

        send_message(side, line, MSG_PRIORITY);

        if (atomic_load(&running) && !signal_received) {
            printf("> ");
            fflush(stdout);
        }
    }

    // Если завершение инициировано нами,
    // уведомляем вторую сторону.
    if (!atomic_load(&peer_finished)) {
        send_exit_message(side);
    }

    atomic_store(&running, 0);

    pthread_join(receiver, NULL);

    mq_close(inbox);
    mq_close(outbox);

    // Удалять очереди имеет право только создатель.
    if (creator) {
        char name1[QUEUE_NAME_SIZE];
        char name2[QUEUE_NAME_SIZE];

        snprintf(name1, sizeof(name1), "/%s_1", argv[1]);
        snprintf(name2, sizeof(name2), "/%s_2", argv[1]);

        mq_unlink(name1);
        mq_unlink(name2);

        printf("Очереди удалены\n");
    }

    printf("Чат завершён\n");

    return 0;
}
