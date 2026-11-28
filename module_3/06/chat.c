#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>

#define PORT 50000
#define BUFFER_SIZE 1024
#define NAME_SIZE 32

static int sock = -1;
static volatile sig_atomic_t running = 1;
static char username[NAME_SIZE];

static void stop_chat(int sig)
{
    (void)sig;
    running = 0;
}

/* Отправка широковещательного сообщения */
static int broadcast_message(const char *message)
{
    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_port = htons(PORT),
        .sin_addr.s_addr = INADDR_BROADCAST
    };

    if (sendto(sock, message, strlen(message), 0,
               (struct sockaddr *)&address,
               sizeof(address)) < 0) {
        perror("sendto");
        return -1;
    }

    return 0;
}

/* Обработка входящего сообщения */
static void receive_message(void)
{
    char buffer[BUFFER_SIZE];

    ssize_t length = recvfrom(sock, buffer,
                              sizeof(buffer) - 1,
                              0, NULL, NULL);

    if (length < 0) {
        if (errno != EINTR)
            perror("recvfrom");
        return;
    }

    buffer[length] = '\0';

    char *separator = strchr(buffer, '|');
    if (!separator)
        return;

    *separator = '\0';

    char *type = buffer;
    char *sender = separator + 1;

    char *text = strchr(sender, '|');
    if (text)
        *text++ = '\0';

    /* Не показываем собственные сообщения */
    if (strcmp(sender, username) == 0)
        return;

    if (strcmp(type, "JOIN") == 0 && !text) {
        printf("[Система] %s подключился к чату.\n", sender);
    } else if (strcmp(type, "LEAVE") == 0 && !text) {
        printf("[Система] %s покинул чат.\n", sender);
    } else if (strcmp(type, "MSG") == 0 && text) {
        printf("[%s]: %s\n", sender, text);
    } else {
        return;
    }

    fflush(stdout);
}

int main(int argc, char *argv[])
{
    if (argc != 2 || argv[1][0] == '\0' ||
        strlen(argv[1]) >= NAME_SIZE) {
        fprintf(stderr, "Использование: %s <имя>\n", argv[0]);
        return EXIT_FAILURE;
    }

    snprintf(username, sizeof(username), "%s", argv[1]);

    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        perror("socket");
        return EXIT_FAILURE;
    }

    int option = 1;

    if (setsockopt(sock, SOL_SOCKET, SO_BROADCAST,
                   &option, sizeof(option)) < 0 ||
        setsockopt(sock, SOL_SOCKET, SO_REUSEADDR,
                   &option, sizeof(option)) < 0) {
        perror("setsockopt");
        close(sock);
        return EXIT_FAILURE;
    }

#ifdef SO_REUSEPORT
    if (setsockopt(sock, SOL_SOCKET, SO_REUSEPORT,
                   &option, sizeof(option)) < 0) {
        perror("setsockopt SO_REUSEPORT");
        close(sock);
        return EXIT_FAILURE;
    }
#endif

    struct sockaddr_in local = {
        .sin_family = AF_INET,
        .sin_port = htons(PORT),
        .sin_addr.s_addr = INADDR_ANY
    };

    if (bind(sock, (struct sockaddr *)&local,
             sizeof(local)) < 0) {
        perror("bind");
        close(sock);
        return EXIT_FAILURE;
    }

    struct sigaction action = {0};
    action.sa_handler = stop_chat;
    sigemptyset(&action.sa_mask);

    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);

    char message[BUFFER_SIZE];
    snprintf(message, sizeof(message), "JOIN|%s", username);
    broadcast_message(message);

    printf("Вы вошли в чат как %s.\n", username);
    printf("Введите сообщение или /exit для выхода.\n");

    while (running) {
        fd_set readfds;

        FD_ZERO(&readfds);
        FD_SET(sock, &readfds);
        FD_SET(STDIN_FILENO, &readfds);

        int max_fd = sock > STDIN_FILENO ? sock : STDIN_FILENO;

        int result = select(max_fd + 1, &readfds,
                            NULL, NULL, NULL);

        if (result < 0) {
            if (errno == EINTR)
                continue;

            perror("select");
            break;
        }

        if (FD_ISSET(sock, &readfds))
            receive_message();

        if (FD_ISSET(STDIN_FILENO, &readfds)) {
            if (!fgets(message, sizeof(message), stdin)) {
                running = 0;
                break;
            }

            message[strcspn(message, "\n")] = '\0';

            if (strcmp(message, "/exit") == 0) {
                running = 0;
                break;
            }

            if (message[0] != '\0') {
                char packet[BUFFER_SIZE];

                int length = snprintf(packet, sizeof(packet),
                                    "MSG|%s|%s", username, message);

                if (length < 0 || (size_t)length >= sizeof(packet)) {
                    fprintf(stderr, "Сообщение слишком длинное.\n");
                    continue;
                }

                broadcast_message(packet);
            }
        }
    }

    snprintf(message, sizeof(message), "LEAVE|%s", username);
    broadcast_message(message);

    printf("\nВы вышли из чата.\n");

    close(sock);
    return EXIT_SUCCESS;
}
