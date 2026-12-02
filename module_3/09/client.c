#define _POSIX_C_SOURCE 200809L

#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <errno.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>

static volatile sig_atomic_t stopping = 0;

// Обработчик сигналов завершения
static void handle_signal(int sig)
{
    (void)sig;
    stopping = 1;
}

// Ожидание ответа от сервера
static int wait_reply(
    int sock,
    struct in_addr server_ip,
    uint16_t client_port)
{
    while (!stopping) {
        Packet packet;

        int result = receive_packet(sock, &packet);

        if (result < 0) {
            if (errno == EINTR)
                continue;

            if (errno == EAGAIN ||
                errno == EWOULDBLOCK) {
                printf("[TIMEOUT] No server response\n");
                return 0;
            }

            perror("receive_packet");
            return -1;
        }

        if (result == 0)
            continue;

        // Принимаем только ответы нужного сервера
        if (packet.source_ip.s_addr != server_ip.s_addr ||
            packet.source_port != SERVER_PORT ||
            packet.destination_port != client_port ||
            packet.type != MSG_REPLY)
            continue;

        printf("[SERVER] %s\n", packet.text);

        return 0;
    }

    return 0;
}

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr,
                "Usage: %s <server_ip> <client_port>\n",
                argv[0]);

        return EXIT_FAILURE;
    }

    // Проверяем IP-адрес сервера
    struct in_addr server_ip;

    if (inet_pton(AF_INET, argv[1], &server_ip) != 1) {
        fprintf(stderr, "Invalid server IP\n");
        return EXIT_FAILURE;
    }

    // Проверяем порт клиента
    char *end;

    errno = 0;
    long port = strtol(argv[2], &end, 10);

    if (errno != 0 || end == argv[2] ||
        *end != '\0' || port < 1 ||
        port > 65535 || port == SERVER_PORT) {

        fprintf(stderr, "Invalid client port\n");
        return EXIT_FAILURE;
    }

    uint16_t client_port = (uint16_t)port;

    // Настраиваем обработку сигналов
    struct sigaction sa = {0};

    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    if (sigaction(SIGINT, &sa, NULL) < 0 ||
        sigaction(SIGTERM, &sa, NULL) < 0) {
        perror("sigaction");
        return EXIT_FAILURE;
    }

    // Создаём RAW-сокет
    int sock = create_raw_socket();

    if (sock < 0) {
        perror("socket");
        return EXIT_FAILURE;
    }

    // Ограничиваем время ожидания ответа
    struct timeval timeout = {
        .tv_sec = 3,
        .tv_usec = 0
    };

    if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
                   &timeout, sizeof(timeout)) < 0) {
        perror("setsockopt");
        close(sock);
        return EXIT_FAILURE;
    }

    printf("Echo client started. Port: %u\n",
           (unsigned)client_port);

    printf("Server: %s:%d\n", argv[1], SERVER_PORT);
    printf("Type 'exit' to disconnect\n\n");

    // Оставляем место для номера сообщения в ответе
    char text[MAX_MESSAGE - 32];

    while (!stopping) {
        printf("> ");
        fflush(stdout);

        if (fgets(text, sizeof(text), stdin) == NULL)
            break;

        if (stopping)
            break;

        // Проверяем, поместилась ли строка целиком
        if (strchr(text, '\n') == NULL && !feof(stdin)) {
            int ch;

            while (!stopping &&
                   (ch = getchar()) != '\n' &&
                   ch != EOF) {
            }

            fprintf(stderr, "Message is too long\n");
            continue;
        }

        text[strcspn(text, "\n")] = '\0';

        if (strcmp(text, "exit") == 0)
            break;

        if (text[0] == '\0')
            continue;

        // Отправляем сообщение серверу
        if (send_packet(
                sock,
                server_ip,
                client_port,
                SERVER_PORT,
                MSG_DATA,
                text) < 0) {

            perror("send_packet");
            break;
        }

        // Ожидаем ответ с порядковым номером
        if (wait_reply(sock, server_ip, client_port) < 0)
            break;
    }

    // Уведомляем сервер о завершении клиента
    if (send_packet(
            sock,
            server_ip,
            client_port,
            SERVER_PORT,
            MSG_CLOSE,
            "") < 0) {

        perror("send_packet MSG_CLOSE");
    } else {
        printf("\n[DISCONNECT] Close message sent\n");
    }

    close(sock);

    printf("Client stopped\n");

    return EXIT_SUCCESS;
}